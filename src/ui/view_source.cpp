#include "../detail/vector_image_cache.hpp"
#include "view_syntax.hpp"
#include "view_widgets.hpp"
#include <kumihimo/ui/view_source.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/text/text.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <unordered_set>
#include <utility>

namespace kumihimo::authoring {
namespace {

using namespace view_syntax;

// A value an expression reads: a string, a number or a bool, as a record's field holds one.
using Scalar = ViewField;
std::string type_of(const Scalar& value) {
    static const char* const names[] = {"a string", "a number", "a bool"};
    return names[value.index()];
}

// The identity of a file `path` names in the file `from`, as import_path makes it, for a file of this extension.
std::optional<std::string> resource_path(std::string_view path, std::string_view from, std::string_view extension) {
    if (path.empty() || path.front() == '/' || path.find_first_of("\\:") != std::string_view::npos ||
        path.size() <= extension.size() || !path.ends_with(extension))
        return std::nullopt;
    std::vector<std::string_view> segments;
    // The folders of the importing file, then the path's segments.
    for (std::size_t at = 0, slash; (slash = from.find('/', at)) != std::string_view::npos; at = slash + 1)
        segments.push_back(from.substr(at, slash - at));
    for (std::size_t at = 0; at <= path.size();) {
        const auto slash = std::min(path.find('/', at), path.size());
        const auto segment = path.substr(at, slash - at);
        at = slash + 1;
        if (segment.empty()) return std::nullopt;
        if (segment == ".") continue;
        if (segment == "..") {
            if (segments.empty()) return std::nullopt;
            segments.pop_back();
            continue;
        }
        segments.push_back(segment);
    }
    std::string joined;
    for (const auto segment : segments) joined += (joined.empty() ? "" : "/") + std::string(segment);
    return joined;
}

// The type a state of the scope holds, in the order of ViewScope::State's alternatives.
constexpr ViewStateTypes state_types[] = {
    ViewStateTypes::boolean, ViewStateTypes::text_edit, ViewStateTypes::integer, ViewStateTypes::decimal,
    ViewStateTypes::string,  ViewStateTypes::color,     ViewStateTypes::real,    ViewStateTypes::column_widths};

} // namespace

// A parsed view: its name and element tree, the files it loaded and the components each file's elements may use.
struct detail::ViewTree {
    std::string name;
    std::vector<Requirement> interface; // What the view declares it reaches; empty when it declares nothing.
    Node root;
    std::vector<std::string> files; // The view's file, then each file it imports, in the order they were loaded.
    std::deque<Component> components;
    // For each file, by the name it uses: its own components and those it imports.
    std::vector<std::map<std::string, const Component*, std::less<>>> visible;
    // For each file, by name: why a component a file it imports defines is not usable there, which an element of
    // that kind is told.
    std::vector<std::map<std::string, std::string, std::less<>>> hidden;
    // Each file's styles in source order, those of an imported file before those of the file importing it.
    std::deque<Style> styles;
    // For each file, by the name it uses: its own styles and those the files it imports share.
    std::vector<std::map<std::string, const Style*, std::less<>>> visible_styles;
    // For each file, by name: why a style a file it imports declares is not usable there.
    std::vector<std::map<std::string, std::string, std::less<>>> hidden_styles;
    // The class of a style: its name, qualified by its file, so no other file's style and no host class shares it.
    std::string class_of(const Style& style) const { return files[style.module] + "#" + style.name; }
    // Why a file can use no style of this name.
    std::string missing_style(std::size_t module, const std::string& named) const {
        const auto why = hidden_styles[module].find(named);
        return why != hidden_styles[module].end()
                   ? why->second
                   : "No style named '" + named + "' is declared in this file or a file it imports.";
    }
    static bool has_variant(const Style& style, std::string_view named) {
        return std::any_of(style.body.children.begin(), style.body.children.end(), [&](const Node& block) {
            return block.kind.starts_with("variant ") && block.variable == named;
        });
    }
    // The class C++ gives an element for a style the first file reaches, or for one of its variants.
    Result<std::string> style_class(std::string_view named, std::string_view variant) const {
        const auto fail = [](std::string message) {
            return Result<std::string>{std::nullopt, {{"view_name", Severity::error, {}, std::move(message)}}};
        };
        const auto found = visible_styles.front().find(named);
        if (found == visible_styles.front().end()) return fail(missing_style(0, std::string(named)));
        if (variant.empty()) return {class_of(*found->second), {}};
        if (!has_variant(*found->second, variant))
            return fail("The style " + std::string(named) + " declares no variant '" + std::string(variant) + "'.");
        return {class_of(*found->second) + "." + std::string(variant), {}};
    }
    // A file's `import shader "<file>" as <Alias>` or `import image "<file>" as <Alias>`: the resource's identity
    // and the import's span in that file.
    struct ShaderImport {
        std::string file;
        SourceSpan span;
    };
    // For each file, by alias: the shaders, the images and the fonts it imports itself.
    std::vector<std::map<std::string, ShaderImport, std::less<>>> shaders, images, fonts;
    std::vector<std::string> shader_files; // Each shader file imported, once, in the order they were loaded.
    std::vector<std::string> image_files;  // Each image file imported, once, in the order they were loaded.
    std::vector<std::string> font_files;   // Each font file imported, once, in the order they were loaded.
    // For each file, by alias: the markup of the icons it imports itself, which parsed when it was loaded.
    std::vector<std::map<std::string, std::shared_ptr<const std::string>, std::less<>>> icons;
    std::map<std::string, std::shared_ptr<const std::string>, std::less<>> icon_sources; // By identity.
    std::vector<std::string> icon_files; // Each icon file imported, once, in the order they were loaded.
    std::deque<TokenDeclaration> tokens; // Each file's tokens in source order, as styles are.
    // For each file, by name: its own tokens and those of the files it imports.
    std::vector<std::map<std::string, const TokenDeclaration*, std::less<>>> visible_tokens;
    std::deque<ThemeDeclaration> themes;   // Each file's themes, as tokens are.
    std::vector<std::string> theme_names;  // Their names, in the same order.
    std::deque<RecordDeclaration> records; // Each file's records, as tokens are.
    // For each file, by name: its own records and those of the files it imports.
    std::vector<std::map<std::string, const RecordDeclaration*, std::less<>>> visible_records;
    // A record the view's own file reaches by name, or null.
    const RecordDeclaration* record(std::string_view named) const {
        const auto found = visible_records.front().find(named);
        return found == visible_records.front().end() ? nullptr : found->second;
    }
    // What loading the view warns of, which check_view reports too.
    std::vector<Diagnostic> warnings;
};

// The elements a mounted view composed, each kept with the names it read, by its node. Only an element that its node
// and those names determine is kept: one inside a component or a `for` also depends on what surrounds it.
struct detail::ViewMemo {
    struct Name {
        std::string_view text; // Its key in `names`.
        std::vector<std::uint64_t> revisions;
        std::uint64_t checked = 0,
                      changed = 0; // The compositions that last compared the revisions and saw them differ.
    };
    // A component instance with local state the composition used: its path, what may hide it and its states' names and
    // serials.
    struct Instance {
        std::string path;
        std::vector<std::string> within;
        std::vector<std::pair<std::string, std::uint64_t>> states;
    };
    struct Kept {
        Element element;
        std::vector<Name*> names;
        std::vector<Instance> instances;
        std::vector<std::string> hidden; // The content it left out as hidden.
        std::uint64_t composition;
        std::size_t expanded; // Elements composed, itself included.
    };
    // The rows a Table or VirtualGrid made from a list, which its later compositions share while the names they
    // were made from hold the same values.
    struct Rows {
        std::variant<SharedRows<TableRow>, SharedRows<VirtualItem>> rows;
        std::vector<Name*> names;
        std::uint64_t made, used; // The compositions that made them and that last used them.
    };
    // An element's node and what else its rows were made from, such as the fields its columns show.
    using RowsKey = std::pair<const Node*, std::vector<std::string>>;
    std::map<std::string, Name, std::less<>> names;
    std::map<const Node*, Kept> kept;
    std::map<RowsKey, Rows> rows;
    std::uint64_t composition = 0;
    std::pair<std::uint64_t, std::uint64_t> scopes; // The entries the scopes held.
    std::vector<Name*> read;                        // The names this composition read, in order.
    std::vector<Instance> instances;                // The instances with local state it composed, in order.
    std::vector<std::string> hidden;                // The content it left out as hidden, in order.
    ViewScope own;                                  // The local states, by the names ViewLoader::own_name gives.
    // Stands for what a host function answers, such as the shaders it registered, which can change unseen.
    static constexpr std::string_view host = "";

    void begin(const ViewScope& bound, const ViewScope& fallback) {
        const std::pair now{bound.changes_, fallback.changes_};
        std::erase_if(rows, [&](const auto& entry) { return entry.second.used < composition; });
        if (now != scopes) {
            rows.clear();
            kept.clear();
            names.clear();
            scopes = now;
        }
        // Keyed instances come and go without end; start over once most of the states kept belong to ones that left.
        std::size_t live = 0;
        for (const auto& instance : instances) live += instance.states.size();
        if (own.states_.size() > 2 * live + 64) {
            rows.clear();
            kept.clear();
            names.clear();
            own = {};
        }
        ++composition;
        read.clear();
        instances.clear();
        hidden.clear();
    }
    void refresh(Name& name, const ViewScope& bound, const ViewScope& fallback) {
        if (name.checked == composition) return;
        name.checked = composition;
        std::vector<std::uint64_t> now;
        bool known = name.text != host;
        try {
            (own.contains(name.text) ? own : bound.contains(name.text) ? bound : fallback).revisions(name.text, now);
        } catch (const ReactiveError&) {
            known = false;
        }
        if (known && now == name.revisions) return;
        name.revisions = std::move(now);
        name.changed = composition;
    }
    void note(std::string_view text, const ViewScope& bound, const ViewScope& fallback) {
        auto found = names.find(text);
        if (found == names.end()) {
            found = names.try_emplace(std::string(text)).first;
            found->second.text = found->first;
        }
        refresh(found->second, bound, fallback);
        read.push_back(&found->second);
    }
};
std::shared_ptr<detail::ViewMemo> detail::view_memo() { return std::make_shared<ViewMemo>(); }

void ViewScope::revisions(std::string_view name, std::vector<std::uint64_t>& out) const {
    if (const auto found = values_.find(name); found != values_.end()) out.push_back(found->second.revision());
    if (const auto found = states_.find(name); found != states_.end())
        out.push_back(std::visit([](const auto& state) { return state.revision(); }, found->second));
    if (const auto found = lists_.find(name); found != lists_.end())
        out.push_back(std::visit([](const auto& list) { return list.revision(); }, found->second));
    if (const auto found = data_.find(name); found != data_.end())
        out.push_back(found->second.revision(found->second.value.get()));
}

// Composes parsed elements with the C++ form functions, reporting every problem it finds. A name resolves to a
// prop of the component being composed or an item of an enclosing `for`, then to what the view binds, then to the
// fallback's entry of that name. Expressions, conditions and lists are read when the view is composed.
struct detail::ViewLoader {
    const ViewScope& bound; // What the view binds itself.
    const ViewScope& fallback;
    const ViewTree& tree;
    ViewMemo* memo = nullptr; // Keeps the elements of a mounted view between compositions.
    // The instance the view composes in, whose store holds the states its components declare; null where there is none.
    const Scope* instances = nullptr;
    // The local states of the instances composed, by own_name; a mounted view's are its memo's.
    ViewScope own_states;
    ViewScope& own() { return memo ? memo->own : own_states; }
    const ViewScope& own() const { return memo ? memo->own : own_states; }
    // The name an instance's state has among them. `@` starts no name a view writes.
    static std::string own_name(const std::string& path, const std::string& name) { return "@" + path + "#" + name; }
    static bool is_own(std::string_view name) { return name.starts_with('@'); }
    // A name as its declaration writes it.
    static std::string declared_name(std::string_view name) {
        return std::string(is_own(name) ? name.substr(name.rfind('#') + 1) : name);
    }
    // The hidden-able content being composed, outermost first: a collapsible Section's or a Tab's.
    std::vector<std::string> hiding;
    std::vector<Diagnostic> errors;
    // The children of the element being lowered, whose `width_layout` blocks are its own.
    const std::vector<Node>* element_children = nullptr;
    // ComboBox lists, ColorPicker panels and MenuBar menus, composed right after the element that made them, or after
    // the Toolbar around it, which holds controls alone.
    std::vector<Element> lists;
    bool in_toolbar = false;
    // The first ComboBox and its file, which a root that is itself a ComboBox or ColorPicker names.
    std::optional<std::pair<std::size_t, SourceSpan>> list_owner;
    // A prop of the component being composed or an item of an enclosing loop. A record item is its name without a
    // value, followed by each of its fields as `<item>.<field>`; a command prop holds the name its command has in
    // the scope, which only `on activate:` requests, and a binding prop the name its state has there, which
    // `bind(<prop>)` binds and an expression reads.
    struct Local {
        std::string name;
        std::optional<Scalar> value;
        bool command = false;
        bool binding = false;
        CommandArguments arguments; // What a command prop's command is requested with.
        // A `for` item of a list declared as `list<Record>`: the record it is, whose fields alone it has. For a prop
        // that passes such a list on, the record its items are.
        const RecordDeclaration* record = nullptr;
        // Set for a prop that passes on host data, a list or a host element, whose value is its name in the scope.
        std::optional<Prop::Type> passes = std::nullopt;
    };
    std::vector<Local> locals; // Innermost last.
    // Each `for` being composed, innermost last: the element nesting it repeats elements at, whether it repeats over
    // records, and the keys its elements took so far.
    struct Repetition {
        const Node* loop;
        std::size_t depth;
        bool records;
        std::vector<Scalar> keys;
    };
    std::vector<Repetition> repetitions;
    std::size_t depth = 0; // Elements being composed, outermost first.
    bool styling = false;  // Whether a style's declarations are being made, which read no names.
    // The properties of the element or style block being lowered, where a `shape` and a shader `background` given
    // together make a shaped fill.
    const std::vector<Property>* together = nullptr;
    // The theme bindings of the style rule being made, which `token(<name>)` adds to.
    std::vector<ThemeBinding>* bindings = nullptr;
    // Each token's default, made once for the styles that read it; none where the default is wrong.
    std::map<const TokenDeclaration*, std::optional<ThemeValue>> token_values;
    // What an invocation passes to a named slot, where it was written and whether a Slot placed it.
    struct Fill {
        std::vector<Element> content;
        SourceSpan span;
        bool placed = false;
        // For a slot that passes props, which composes its content where it is placed: what was written, with the
        // local names it reaches there. Only a check, which composes every arm, holds more than one.
        std::vector<std::pair<const Node*, std::vector<Local>>> passed = {};
    };
    // The content each component invocation passes to its default Slot and its named slots, innermost last, and
    // whether a Slot placed it.
    struct Slotted {
        const std::vector<Element>* content;
        std::map<std::string, Fill, std::less<>>* named;
        bool placed = false;
    };
    std::vector<Slotted> slots;
    // The invocation whose named slots `slot <name> { ... }` fills: its component, the element nesting its children
    // stand at, the slot names its body declares and what each fill composed.
    struct Filling {
        const Component* component;
        std::size_t depth;
        std::set<std::string, std::less<>> declared;
        std::map<std::string, Fill, std::less<>> fills;
    };
    Filling* filling = nullptr;
    std::size_t placing = 0;              // Slots that pass props whose content is being composed.
    std::vector<const Component*> active; // Components being composed, to reject one that uses itself.
    // The ID or key of each component invocation being composed that gives one, outermost first: the owner path
    // that qualifies the IDs its body writes, as `<owner>/<id>`.
    std::vector<std::string> owners;
    // The key keyed() accepted for the element being composed, which a component invocation takes as its owner.
    std::optional<std::string> accepted_key;
    // The ID a component invocation gives the root it is about to compose, which writes none itself.
    std::optional<std::string> root_id;
    std::string qualified(std::string id) const {
        std::string path;
        for (const auto& owner : owners) path += owner + '/';
        return path + id;
    }
    std::vector<std::size_t> modules{0}; // The file whose elements are being composed, innermost last.
    std::size_t expanded = 0;            // Elements composed, bounded by max_document_nodes.
    // check_view composes against values made from the view's interface: every `if` arm and every `for` body once,
    // and what those values cannot know, such as a record's fields, a command family's members and host data's
    // C++ type, is left unchecked rather than reported.
    bool checking = false;
    // Whether to leave out what lowering drops: the content of a collapsed Section and of a Tab that is not selected.
    bool presented_only = false;

    const std::string& file() const { return tree.files[modules.back()]; }
    void report(const char* code, SourceSpan span, std::string message) {
        errors.push_back(view_error(code, file(), span, std::move(message)));
    }
    // The scope that answers for this name.
    // The scope that holds this name; what is read of it, or that nothing is, belongs to the element being composed.
    const ViewScope& scope(std::string_view name) const {
        if (memo) memo->note(name, bound, fallback);
        return is_own(name) ? own() : bound.contains(name) ? bound : fallback;
    }
    // Call before asking a function the host supplied.
    void ask_host() const {
        if (memo) memo->note(ViewMemo::host, bound, fallback);
    }
    const Local* local_entry(std::string_view name) const {
        for (auto it = locals.rbegin(); it != locals.rend(); ++it)
            if (it->name == name) {
                if (static_cast<std::size_t>(&*it - locals.data()) < outer_locals) read_outer = true;
                return &*it;
            }
        return nullptr;
    }
    // While rows are made from a list, how many props and items surround it, and whether one of them was read.
    std::size_t outer_locals = 0;
    mutable bool read_outer = false;
    // The rows of a Table or VirtualGrid, as `make` makes them from what `from` and the names it reads hold, or
    // as an earlier composition made them from the same. `make` returns no value once it reported a problem.
    template<class Row, class Make>
    std::optional<SharedRows<Row>> rows_from(const Node& node, std::vector<std::string> from, const Make& make) {
        if (!memo) {
            auto made = make();
            return made ? std::optional(share_rows(std::move(*made))) : std::nullopt;
        }
        ViewMemo::RowsKey key{&node, std::move(from)};
        if (const auto found = memo->rows.find(key); found != memo->rows.end()) {
            auto& held = found->second;
            for (auto* name : held.names) memo->refresh(*name, bound, fallback);
            if (std::ranges::all_of(held.names, [&](const auto* name) { return name->changed <= held.made; })) {
                memo->read.insert(memo->read.end(), held.names.begin(), held.names.end());
                held.used = memo->composition;
                return std::get<SharedRows<Row>>(held.rows);
            }
            memo->rows.erase(found);
        }
        const auto first = static_cast<std::ptrdiff_t>(memo->read.size());
        const auto outside = std::exchange(outer_locals, locals.size());
        const bool outer = std::exchange(read_outer, false);
        auto made = make();
        outer_locals = outside;
        // A surrounding prop, item or instance state may differ the next time this node is composed.
        const bool own_only = !std::exchange(read_outer, outer || read_outer);
        std::vector<ViewMemo::Name*> names(memo->read.begin() + first, memo->read.end());
        std::ranges::sort(names);
        names.erase(std::ranges::unique(names).begin(), names.end());
        // Every row reads the same names, which the element needs to have read only once.
        memo->read.resize(static_cast<std::size_t>(first));
        memo->read.insert(memo->read.end(), names.begin(), names.end());
        if (!made) return std::nullopt;
        auto shared = share_rows(std::move(*made));
        if (own_only && std::ranges::none_of(names, [](const auto* name) { return is_own(name->text); }))
            memo->rows.insert_or_assign(std::move(key),
                                        ViewMemo::Rows{shared, std::move(names), memo->composition, memo->composition});
        return shared;
    }
    // The record item a dotted name reads a field of, if its first part names one.
    std::optional<std::string_view> record_of(std::string_view name) const {
        const auto dot = name.find('.');
        if (dot == std::string_view::npos) return std::nullopt;
        const auto* entry = local_entry(name.substr(0, dot));
        if (!entry || entry->value) return std::nullopt;
        return name.substr(0, dot);
    }
    // Whether a name reads a prop, an item or an item's field rather than the scope.
    bool local(std::string_view name) const { return local_entry(name) || record_of(name); }
    // The name the scope knows a written name by: the state a binding prop passes on, or the name itself unless it
    // names another prop or an item.
    std::optional<std::string> scoped(const std::string& name) const {
        if (const auto* entry = local_entry(name))
            return entry->binding ? std::optional(std::get<std::string>(*entry->value)) : std::nullopt;
        if (record_of(name)) return std::nullopt;
        return name;
    }

    // How a view uses a name it reaches, which its interface, if it declares one, must allow.
    enum class Reach { read, bind, list, data, command, element };
    // The name the scope knows a list, host data or a host element by: what a prop of that type passes on, or the
    // name itself unless it names another prop or an item.
    std::optional<std::string> passed_on(const std::string& name, Reach reach) const {
        if (const auto* entry = local_entry(name))
            return entry->passes && reach_of(*entry->passes) == reach
                       ? std::optional(std::get<std::string>(*entry->value))
                       : std::nullopt;
        if (record_of(name)) return std::nullopt;
        return name;
    }
    static Reach reach_of(Prop::Type type) {
        return type == Prop::Type::data ? Reach::data : type == Prop::Type::element ? Reach::element : Reach::list;
    }
    static const char* noun_of(Prop::Type type) {
        return type == Prop::Type::data      ? "host data"
               : type == Prop::Type::strings ? "a list of strings"
               : type == Prop::Type::records ? "a list of records"
                                             : "an element the host composes";
    }
    // Whether the view may reach this name in this way: always when it declares no interface, otherwise when its
    // interface declares the name for it. Reports a use the interface does not declare.
    bool reaches(std::string_view name, SourceSpan span, Reach reach) {
        if (tree.interface.empty() || is_own(name)) return true;
        using K = Requirement::Kind;
        using T = Requirement::Type;
        const Requirement* found = nullptr;
        for (const auto& requirement : tree.interface) {
            const bool member = requirement.family && name.size() > requirement.name.size() + 1 &&
                                name.starts_with(requirement.name) && name[requirement.name.size()] == '.';
            if ((!requirement.family && requirement.name == name) || member) found = &requirement;
        }
        const auto list = [](T type) { return type == T::strings || type == T::records; };
        bool allowed = false;
        if (found) switch (reach) {
                case Reach::read:
                    allowed = found->kind == K::binding ||
                              (found->kind == K::input && !list(found->type) && found->type != T::data &&
                               found->type != T::image && found->type != T::font && found->type != T::element);
                    break;
                case Reach::bind:
                    allowed = found->kind == K::binding;
                    break;
                case Reach::list:
                    allowed = found->kind == K::input && list(found->type);
                    break;
                case Reach::data:
                    allowed = found->kind == K::input && (found->type == T::data || found->type == T::image);
                    break;
                case Reach::command:
                    allowed = found->kind == K::command;
                    break;
                case Reach::element:
                    allowed = found->kind == K::input && found->type == T::element;
                    break;
            }
        if (allowed) return true;
        const std::string text(name);
        const char* const examples[] = {"input <name>: string", "binding <name>: <type>", "input <name>: list<record>",
                                        "input <name>: data",   "command <name>",         "input <name>: element"};
        auto example = std::string(examples[static_cast<int>(reach)]);
        example.replace(example.find("<name>"), 6, text);
        const char* const uses[] = {"reads", "binds", "repeats over", "reads as host data", "requests", "places"};
        report("view_name", span,
               found ? "The view " + std::string(uses[static_cast<int>(reach)]) + " '" + text +
                           "', which its interface declares otherwise; declare it as `" + example + "`."
                     : "Declare '" + text + "' in the view's interface, such as `" + example + "`.");
        return false;
    }
    // Whether a command family of the view's interface names this command.
    bool family_member(std::string_view name) const {
        return std::any_of(tree.interface.begin(), tree.interface.end(), [&](const Requirement& requirement) {
            return requirement.family && name.size() > requirement.name.size() + 1 &&
                   name.starts_with(requirement.name) && name[requirement.name.size()] == '.';
        });
    }
    // Checks every name the view's interface declares against what the host supplies, at its declaration, before
    // anything is composed. A command family's members are checked where the view requests them.
    void check_interface() {
        using K = Requirement::Kind;
        using T = Requirement::Type;
        for (const auto& requirement : tree.interface) {
            if (requirement.family) continue;
            const auto& names = scope(requirement.name);
            const auto state = names.states_.find(requirement.name);
            // The state's alternative: bool, text edit, int, float, string, color, double, column widths.
            const int held = state == names.states_.end() ? -1 : static_cast<int>(state->second.index());
            const auto list = names.lists_.find(requirement.name);
            const int listed = list == names.lists_.end() ? -1 : static_cast<int>(list->second.index());
            const auto is = [&](T type) {
                switch (type) {
                    case T::boolean:
                        return held == 0;
                    case T::text_edit:
                        return held == 1;
                    case T::integer:
                        return held == 2;
                    case T::decimal:
                        return held == 3;
                    case T::number:
                        return held == 2 || held == 3 || held == 6;
                    case T::real:
                        return held == 6;
                    case T::string:
                        return held == 4;
                    case T::color:
                        return held == 5;
                    case T::widths:
                        return held == 7;
                    default:
                        return false;
                }
            };
            bool supplied = false;
            if (requirement.kind == K::command) {
                const auto found = names.commands_.find(requirement.name);
                supplied = found != names.commands_.end();
                if (supplied && requirement.parameters) check_parameters(requirement, found->second.parameters());
            } else if (requirement.kind == K::binding)
                supplied = is(requirement.type);
            else if (requirement.type == T::string)
                supplied = names.values_.contains(requirement.name) || is(T::string);
            else if (requirement.type == T::strings || requirement.type == T::records)
                supplied = listed == (requirement.type == T::strings ? 0 : 1);
            else if (requirement.type == T::data)
                supplied = names.data_.contains(requirement.name);
            else if (requirement.type == T::image) {
                const auto found = names.data_.find(requirement.name);
                supplied = found != names.data_.end() && found->second.type == std::type_index(typeid(ImageHandle));
            } else if (requirement.type == T::font)
                supplied = bound.fonts_.contains(requirement.name) || fallback.fonts_.contains(requirement.name);
            else if (requirement.type == T::element)
                supplied = names.elements_.contains(requirement.name);
            else
                supplied = is(requirement.type);
            if (supplied) continue;
            const char* const types[] = {"a string",
                                         "a bool",
                                         "an int",
                                         "a float",
                                         "an int, float or double",
                                         "a text edit",
                                         "a color",
                                         "a list of strings",
                                         "a list of records",
                                         "host data",
                                         "an ImageHandle given as host data",
                                         "a font registered under the name",
                                         "an element the host composes",
                                         "a double",
                                         "a column_widths",
                                         ""};
            const std::string type = types[static_cast<int>(requirement.type)];
            const auto need = requirement.kind == K::command   ? std::string("a registered command")
                              : requirement.kind == K::binding ? type + " state to bind"
                              : requirement.type == T::data || requirement.type == T::image ||
                                      requirement.type == T::font || requirement.type == T::element
                                  ? type
                                  : type + " to read";
            report("view_interface", requirement.span,
                   names.contains(requirement.name)
                       ? "'" + requirement.name + "' is not " + need + ", which the view's interface declares."
                       : "The host supplies nothing named '" + requirement.name + "'; the view's interface needs " +
                             need + ".");
        }
    }

    // Checks the parameters a command's declaration names against the host's command: each one it declares the
    // command takes, of a type its values convert to, and each one the command requires without a default it declares.
    void check_parameters(const Requirement& requirement, const std::vector<CommandParameter>& taken) {
        for (const auto& declared : *requirement.parameters) {
            const auto found = std::find_if(taken.begin(), taken.end(),
                                            [&](const CommandParameter& p) { return p.name == declared.name; });
            if (found == taken.end()) {
                report("view_interface", declared.span,
                       "The host's '" + requirement.name + "' takes no parameter `" + declared.name + "`.");
                continue;
            }
            if (const auto why = mismatch(declared.type, *found))
                report("view_interface", declared.span,
                       "The host's '" + requirement.name + "' takes `" + declared.name + "` as " + spelled(*found) +
                           ": " + *why + ".");
        }
        for (const auto& parameter : taken)
            if (parameter.required && !parameter.default_value &&
                std::none_of(requirement.parameters->begin(), requirement.parameters->end(),
                             [&](const Requirement::Parameter& declared) { return declared.name == parameter.name; }))
                report("view_interface", requirement.span,
                       "The host's '" + requirement.name + "' requires `" + parameter.name +
                           "`; declare it among the command's parameters.");
    }
    // A host parameter's type as a view writes it, such as `list<record { id: string }>`.
    static std::string spelled(const CommandParameter& p, bool outer = true) {
        using P = CommandParameterType;
        std::string made;
        switch (p.type) {
            case P::boolean:
                made = "bool";
                break;
            case P::number:
                made = "number";
                break;
            case P::string:
            case P::enumeration:
            case P::object_id:
                made = "string";
                break;
            case P::list:
                made = "list<" + (p.fields.size() == 1 ? spelled(p.fields.front(), false) : std::string()) + ">";
                break;
            case P::record:
                made = "record {";
                for (const auto& field : p.fields) made += " " + field.name + ": " + spelled(field) + "";
                made += " }";
                break;
        }
        return outer && !p.required && !p.default_value ? "optional<" + made + ">" : made;
    }
    // Why values of a written type do not convert to a host parameter, or nothing when they do: a string to a string,
    // enumeration or object ID, a bool or number to its own, a list's items to its item and a record's fields to the
    // host record's, each of which it declares, every one the host requires without a default included. An optional
    // type needs a parameter the host does not require.
    std::optional<std::string> mismatch(const TypeName& type, const CommandParameter& host) const {
        using K = TypeName::Kind;
        using P = CommandParameterType;
        if (type.kind == K::optional) {
            if (host.required && !host.default_value) return "it is required, so declare it without optional<...>";
            return mismatch(type.item.front(), host);
        }
        const auto declare = "declare it as " + spelled(host, false);
        switch (type.kind) {
            case K::string:
                if (host.type == P::string || host.type == P::enumeration || host.type == P::object_id) return {};
                return declare;
            case K::boolean:
                if (host.type == P::boolean) return {};
                return declare;
            case K::number:
                if (host.type == P::number) return {};
                return declare;
            case K::list:
                if (host.type != P::list || host.fields.size() != 1) return declare;
                if (const auto why = mismatch(type.item.front(), host.fields.front())) return "its items: " + *why;
                return {};
            case K::record: {
                if (host.type != P::record) return declare;
                const auto* record = tree.record(type.record);
                if (!record) return {};
                for (const auto& field : record->fields) {
                    const auto taken = std::find_if(host.fields.begin(), host.fields.end(),
                                                    [&](const CommandParameter& p) { return p.name == field.name; });
                    if (taken == host.fields.end())
                        return "record " + record->name + " declares field `" + field.name +
                               "`, which it does not take";
                    if (const auto why = mismatch(field.type, *taken))
                        return "record " + record->name + "'s field `" + field.name + "`: " + *why;
                }
                for (const auto& field : host.fields)
                    if (field.required && !field.default_value &&
                        std::none_of(record->fields.begin(), record->fields.end(),
                                     [&](const RecordDeclaration::Field& f) { return f.name == field.name; }))
                        return "it requires field `" + field.name + "`, which record " + record->name +
                               " does not declare";
                return {};
            }
            case K::image:
            case K::font:
                // The resource's identity, the file it imports or a host font's name.
                if (host.type == P::string || host.type == P::object_id) return {};
                return declare + ", or give it a string or object ID parameter";
            case K::optional:
                break;
        }
        return {};
    }
    // The parameter a written type declares, for a command check_view makes up: an optional one is not required.
    static CommandParameter parameter_of(const ViewTree& tree, std::string name, const TypeName& type) {
        using K = TypeName::Kind;
        using P = CommandParameterType;
        if (type.kind == K::optional) {
            auto made = parameter_of(tree, std::move(name), type.item.front());
            made.required = false;
            return made;
        }
        CommandParameter made{.name = std::move(name)};
        switch (type.kind) {
            case K::string:
            case K::image:
            case K::font:
                made.type = P::string;
                break;
            case K::boolean:
                made.type = P::boolean;
                break;
            case K::number:
                made.type = P::number;
                break;
            case K::list:
                made.type = P::list;
                made.fields.push_back(parameter_of(tree, "item", type.item.front()));
                break;
            case K::record:
                made.type = P::record;
                if (const auto* record = tree.record(type.record))
                    for (const auto& field : record->fields)
                        made.fields.push_back(parameter_of(tree, field.name, field.type));
                break;
            case K::optional:
                break;
        }
        return made;
    }

    // The font the host registered under this name, preferring what the view binds. A host table, not a scope
    // name: interfaces declare no fonts, and check_view, which has no host, leaves them unchecked.
    std::optional<FontId> font(std::string_view name, SourceSpan span) {
        // A font the file imports, which the host's fonts resolve to the FontId its text service has the face of.
        const auto& imports = tree.fonts[modules.back()];
        if (const auto import = imports.find(name); import != imports.end()) {
            ask_host();
            const auto& resolve = bound.fonts_by_file_ ? bound.fonts_by_file_ : fallback.fonts_by_file_;
            if (!resolve) {
                if (!checking)
                    report("view_import", import->second.span,
                           "Supply the view's fonts to import '" + import->second.file +
                               "', with ViewScope::fonts, LoadedView::fonts or Runtime::view_fonts.");
                return std::nullopt;
            }
            const auto found = resolve(import->second.file);
            if (!found)
                report("view_import", import->second.span, "The host has no font '" + import->second.file + "'.");
            return found;
        }
        for (const auto* names : {&bound, &fallback})
            if (const auto found = names->fonts_.find(name); found != names->fonts_.end()) return found->second;
        if (!checking)
            report("view_name", span,
                   "No font is registered as '" + std::string(name) +
                       "'; the host names its fonts with ViewScope::font or Runtime::font.");
        return std::nullopt;
    }
    // The markup of an icon the file imports under this name, unless a prop or an item hides it, or null.
    const std::string* icon(std::string_view name) const {
        const auto& imports = tree.icons[modules.back()];
        const auto found = imports.find(name);
        return found == imports.end() || local_entry(name) ? nullptr : found->second.get();
    }
    // The value a name holds now.
    std::optional<Scalar> read(const std::string& name, SourceSpan span) {
        if (name == "true" || name == "false") return Scalar(name == "true");
        if (const auto* found = local_entry(name)) {
            if (found->command) {
                report("view_value", span,
                       "'" + name + "' is a command prop, which `on activate: " + name + "` requests.");
                return std::nullopt;
            }
            if (found->binding) return read_scope(std::get<std::string>(*found->value), span);
            if (found->passes) {
                report("view_value", span,
                       "'" + name + "' passes on " + noun_of(*found->passes) + ", which an expression does not read.");
                return std::nullopt;
            }
            if (found->value) return *found->value;
            report("view_value", span, "'" + name + "' is a record; read one of its fields as " + name + ".<field>.");
            return std::nullopt;
        }
        if (const auto record = record_of(name)) {
            const auto field = name.substr(record->size() + 1);
            if (const auto* declared = local_entry(*record)->record) {
                const auto found = std::find_if(declared->fields.begin(), declared->fields.end(),
                                                [&](const RecordDeclaration::Field& f) { return f.name == field; });
                report("view_name", span,
                       found == declared->fields.end()
                           ? "'" + std::string(*record) + "' is a " + declared->name + ", which declares no field '" +
                                 field + "'."
                           : "'" + std::string(*record) + "' has no '" + field + "': its optional field is absent.");
            } else if (!checking) {
                report("view_name", span, "'" + std::string(*record) + "' has no field '" + field + "'.");
            }
            return std::nullopt;
        }
        if (const auto* svg = icon(name)) return Scalar(*svg);
        return read_scope(name, span);
    }
    // The value a name of the scope holds now.
    std::optional<Scalar> read_scope(const std::string& name, SourceSpan span) {
        if (!reaches(name, span, Reach::read)) return std::nullopt;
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
                        else if constexpr (std::is_same_v<T, int> || std::is_same_v<T, float> ||
                                           std::is_same_v<T, double>)
                            value = Scalar(static_cast<double>(state.read()));
                    },
                    found->second);
                if (value) return value;
                report("view_name", span,
                       std::holds_alternative<Signal<HsvColor>>(found->second)
                           ? "'" + declared_name(name) + "' is a color state, which only a ColorPicker binds."
                       : std::holds_alternative<Signal<ColumnWidths>>(found->second)
                           ? "'" + declared_name(name) + "' is a column_widths state, which only a table binds."
                           : "'" + declared_name(name) + "' is a text edit state, which only a TextInput binds.");
                return std::nullopt;
            }
        } catch (const ReactiveError& error) {
            auto diagnostic = error.diagnostic();
            diagnostic.byte_offset = span.begin;
            diagnostic.source = DiagnosticSource{{file(), span}, DiagnosticOrigin::value};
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
        if (written.form == Written::Form::call) {
            report("view_value", written.span,
                   "A command with arguments is requested by `on activate:` or given to a command prop, not read as "
                   "`" +
                       property.name + "`.");
            return std::nullopt;
        }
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
        if (const auto name =
                written.form == Written::Form::name && !icon(written.text) ? scoped(written.text) : std::nullopt) {
            if (!reaches(*name, written.span, Reach::read)) return std::nullopt;
            const auto& names = scope(*name);
            if (const auto found = names.values_.find(*name); found != names.values_.end()) return found->second;
            if (const auto found = names.states_.find(*name); found != names.states_.end())
                if (const auto* state = std::get_if<Signal<std::string>>(&found->second))
                    return Value<std::string>(*state);
        }
        if (auto value = typed<std::string>(property, "a string")) return Value<std::string>(std::move(*value));
        return std::nullopt;
    }
    // A fixed string, such as the label of a widget that does not read one from state.
    std::optional<std::string> literal(const Property& property) { return typed<std::string>(property, "a string"); }
    // The code composition rejects an empty label with, for a widget or for its entries, or null where it takes one.
    static const char* label_code(std::string_view widget, bool entry) {
        struct Codes {
            std::string_view widget;
            const char *own, *entry;
        };
        static constexpr Codes codes[] = {
            {"RadioGroup", "radio_group_label", "radio_group_option_label"},
            {"ComboBox", "combobox_label", "combobox_option_label"},
            {"Tabs", "tabs_label", "tabs_tab_label"},
            {"Accordion", nullptr, "accordion_label"},
            {"Table", "table_label", "table_column_label"},
            {"TreeView", "collection_label", nullptr},
            {"TreeTable", "table_label", "table_column_label"},
            {"ColorPicker", "color_picker_label", nullptr},
            {"ExternalTextureView", "external_texture_label", nullptr},
            {"ProgressBar", "progress_bar_label", nullptr},
            {"LinePlot", "line_plot_label", nullptr},
            {"Toolbar", "toolbar_label", nullptr},
            {"MenuBar", "menu_bar_label", "menu_bar_menu_label"},
            {"MenuBarMenu", nullptr, "menu_label"},
            {"MenuItem", nullptr, "menu_label"},
            {"Menu", "collection_label", "menu_label"},
            {"ContextMenu", "collection_label", "menu_label"},
        };
        for (const auto& found : codes)
            if (found.widget == widget) return entry ? found.entry : found.own;
        return nullptr;
    }
    // Whether a label may be what the view writes. An empty string written here is empty whatever the host supplies, so
    // it is reported without composing; a label read from a name or an expression is left to composition.
    bool labelled(const Property& property, const char* code) {
        const auto& written = property.value;
        if (!code || written.form != Written::Form::string || written.strings.size() != 1 || !written.text.empty())
            return true;
        report(code, written.span, "Give `" + property.name + "` a nonempty string.");
        return false;
    }
    // An ID or an entry's key: a bare name is itself, unless it names a prop or an item.
    std::optional<std::string> identifier(const Property& property) {
        const auto& written = property.value;
        if (written.form == Written::Form::name && !local(written.text)) return written.text;
        return typed<std::string>(property, "a name or a string");
    }
    // The state `bind(<state>)` names, of a type `types` holds, such as "a bool state": a state of the scope or
    // the one a binding prop passes on. `resolved` receives the name the state has in the scope.
    const ViewScope::State* state(const Property& property, ViewStateTypes types, std::string_view type,
                                  std::string* resolved = nullptr) {
        const auto& written = property.value;
        if (written.form != Written::Form::bind) {
            report("view_value", written.span, "Bind `" + property.name + "` to a state: `bind(<state>)`.");
            return nullptr;
        }
        const auto name = scoped(written.text);
        if (!name) {
            report("view_value", written.span,
                   "'" + written.text + "' is a prop or an item, not a state; bind a state or a binding prop.");
            return nullptr;
        }
        if (!reaches(*name, written.span, Reach::bind)) return nullptr;
        const auto& names = scope(*name);
        const auto found = names.states_.find(*name);
        if (found != names.states_.end() && includes(types, state_types[found->second.index()])) {
            if (resolved) *resolved = *name;
            return &found->second;
        }
        const std::string passed = declared_name(*name) == written.text ? "" : " (passed as '" + written.text + "')";
        report("view_name", written.span,
               found != names.states_.end() || names.contains(*name)
                   ? "'" + declared_name(*name) + "'" + passed + " is not " + std::string(type) + "; `" +
                         property.name + "` binds one."
                   : "No state the view reaches is named '" + *name + "'.");
        return nullptr;
    }
    // Whether a property that reads a list or host data names host data.
    bool names_data(const Property& property) {
        const auto& written = property.value;
        const auto name = written.form == Written::Form::name ? passed_on(written.text, Reach::data) : std::nullopt;
        return name && scope(*name).data_.contains(*name);
    }
    // The host data a property names, of any type; the widget that reads it checks its type.
    const ViewScope::Data* data(const Property& property, std::string_view type) {
        const auto& written = property.value;
        const auto name = written.form == Written::Form::name ? passed_on(written.text, Reach::data) : std::nullopt;
        if (!name) {
            report("view_value", written.span,
                   "Name the host data `" + property.name + "` reads, a " + std::string(type) + ".");
            return nullptr;
        }
        if (!reaches(*name, written.span, Reach::data)) return nullptr;
        const auto& names = scope(*name);
        if (const auto found = names.data_.find(*name); found != names.data_.end()) return &found->second;
        report("view_name", written.span,
               names.contains(*name) ? "'" + written.text + "' is not host data; `" + property.name + "` reads a " +
                                           std::string(type) + "."
                                     : "No host data the view reaches is named '" + written.text + "'.");
        return nullptr;
    }
    // What composes the host element a property names.
    const std::function<Element()>* host_element(const Property& property) {
        const auto& written = property.value;
        const auto name = written.form == Written::Form::name ? passed_on(written.text, Reach::element) : std::nullopt;
        if (!name) {
            report("view_value", written.span, "Name the element the host composes for `" + property.name + "`.");
            return nullptr;
        }
        if (!reaches(*name, written.span, Reach::element)) return nullptr;
        const auto& names = scope(*name);
        if (const auto found = names.elements_.find(*name); found != names.elements_.end()) return &found->second;
        report("view_name", written.span,
               names.contains(*name)
                   ? "'" + written.text + "' is not an element the host composes; `" + property.name + "` places one."
                   : "The host composes no element named '" + written.text + "'.");
        return nullptr;
    }
    // The command an event requests: a command name, a command prop, or a prop, item or expression that makes
    // a name, or a command named with arguments, `<command>(<parameter>: <value>, ...)`, which are checked against
    // its parameters. The handle carries the arguments it is requested with; `resolved` receives the name the
    // command has in the scope.
    std::optional<CommandHandle> command(const Property& property, std::string* resolved = nullptr) {
        const auto& written = property.value;
        std::optional<std::string> name;
        const bool call = written.form == Written::Form::call;
        const auto* given = written.form == Written::Form::name || call ? local_entry(written.text) : nullptr;
        if (given && given->command && call)
            report("view_value", written.span,
                   "'" + written.text + "' is a command prop; give its arguments where the invocation gives it.");
        else if (given && given->command)
            name = std::get<std::string>(*given->value);
        else if (call && (given || record_of(written.text)))
            report("view_value", written.span, "'" + written.text + "' is a prop or an item, not a command.");
        else if (call)
            name = written.text;
        else if (given && given->binding)
            report("view_value", written.span,
                   "'" + written.text + "' is a " +
                       (is_own(std::get<std::string>(*given->value)) ? "state" : "binding prop") + ", not a command.");
        else if (written.form == Written::Form::name && !local(written.text))
            name = written.text;
        else if (written.form == Written::Form::name || written.form == Written::Form::expression)
            name = typed<std::string>(property, "a command name");
        else
            report("view_value", written.span, "Name a command after `on " + property.name + ":`.");
        if (!name) return std::nullopt;
        if (!reaches(*name, written.span, Reach::command)) return std::nullopt;
        const auto& names = scope(*name);
        const auto found = names.commands_.find(*name);
        if (found == names.commands_.end()) {
            if (!(checking && family_member(*name)))
                report("view_name", written.span, "No command the view reaches is named '" + *name + "'.");
            return std::nullopt;
        }
        if (resolved) *resolved = *name;
        if (given && given->command) return found->second.with(given->arguments);
        if (!call) {
            for (const auto& parameter : found->second.parameters())
                if (parameter.required && !parameter.default_value) {
                    report("view_property", written.span,
                           "'" + *name + "' needs `" + parameter.name + "`; request it as `" + *name + "(" +
                               parameter.name + ": <value>)`.");
                    return std::nullopt;
                }
            return found->second;
        }
        auto arguments = command_arguments(written, found->second.parameters());
        if (!arguments) return std::nullopt;
        return found->second.with(std::move(*arguments));
    }
    // A record or list field's value as a parameter of a scalar type takes it, or nothing when its type differs.
    static std::optional<CommandValue> converted(const ViewField& value, const CommandParameter& p) {
        using P = CommandParameterType;
        const auto* text = std::get_if<std::string>(&value);
        if ((p.type == P::string || p.type == P::enumeration) && text) return CommandValue{*text};
        if (p.type == P::object_id && text) return CommandValue{CommandObjectId{*text}};
        if (p.type == P::number && std::holds_alternative<double>(value)) return CommandValue{std::get<double>(value)};
        if (p.type == P::boolean && std::holds_alternative<bool>(value)) return CommandValue{std::get<bool>(value)};
        return std::nullopt;
    }
    // A record a record parameter takes from a record's fields: each field it declares that the record has, and every
    // one it requires without a default. `what` names the record where a problem is reported.
    std::optional<CommandValue> record_argument(const ViewRecord& record, const CommandParameter& p,
                                                const std::string& what, SourceSpan span, bool typed) {
        CommandRecord made;
        for (const auto& field : p.fields) {
            const auto found = record.find(field.name);
            if (found == record.end()) {
                // check_view's records of an untyped list have no fields to give.
                if (field.required && !field.default_value && (typed || !checking)) {
                    report("view_value", span,
                           what + " has no field '" + field.name + "', which `" + p.name + "` needs.");
                    return std::nullopt;
                }
                continue;
            }
            if (field.type == CommandParameterType::list || field.type == CommandParameterType::record) {
                report("view_value", span,
                       "`" + p.name + "`'s field `" + field.name + "` takes " + spelled(field) +
                           ", which a record's field does not give.");
                return std::nullopt;
            }
            auto value = converted(found->second, field);
            if (!value) {
                report("view_value", span,
                       what + " has '" + field.name + "' as " + type_of(found->second) + "; `" + p.name +
                           "` takes it as " + spelled(field, false) + ".");
                return std::nullopt;
            }
            made.fields.emplace(field.name, std::move(*value));
        }
        return CommandValue{std::move(made)};
    }
    // A list or record argument: for a record, the item of a `for` over records; for a list, a list the view reaches,
    // whose strings or records give its items.
    std::optional<CommandValue> structured_argument(const Property& argument, const CommandParameter& p,
                                                    const std::string& command) {
        const auto& written = argument.value;
        const bool record = p.type == CommandParameterType::record;
        if (written.form != Written::Form::name) {
            report("view_value", written.span,
                   record ? "Give `" + argument.name + "` a record: the item of a `for` over records."
                          : "Give `" + argument.name + "` a list the view reaches, by its name.");
            return std::nullopt;
        }
        const auto& name = written.text;
        if (record) {
            const auto* entry = local_entry(name);
            if (!entry || entry->value || entry->command || entry->binding) {
                report("view_value", written.span,
                       "'" + name + "' is not a record; give `" + argument.name +
                           "` the item of a `for` over records, which '" + command + "' takes as " + spelled(p) + ".");
                return std::nullopt;
            }
            // The item's fields stand after it among the locals, as the innermost `for` over it pushed them.
            ViewRecord fields;
            const auto prefix = name + ".";
            for (auto it = locals.rbegin(); it != locals.rend() && &*it != entry; ++it)
                if (it->name.starts_with(prefix) && it->value)
                    fields.emplace(it->name.substr(prefix.size()), *it->value);
            return record_argument(fields, p, "'" + name + "'", written.span, entry->record != nullptr);
        }
        const auto reached = passed_on(name, Reach::list);
        if (!reached) {
            report("view_value", written.span,
                   "'" + name + "' is a prop or an item; give `" + argument.name + "` a list the view reaches.");
            return std::nullopt;
        }
        if (!reaches(*reached, written.span, Reach::list)) return std::nullopt;
        const auto& names = scope(*reached);
        const auto found = names.lists_.find(*reached);
        if (found == names.lists_.end()) {
            report("view_name", written.span,
                   names.contains(*reached) ? "'" + name + "' is not a list; `" + argument.name + "` takes one."
                                            : "No list the view reaches is named '" + name + "'.");
            return std::nullopt;
        }
        Items items;
        try {
            std::visit([&](const auto& list) { items = list.share(); }, found->second);
        } catch (const ReactiveError& error) {
            errors.push_back(error.diagnostic());
            return std::nullopt;
        }
        if (p.fields.size() != 1) return std::nullopt;
        const auto& item = p.fields.front();
        CommandList made;
        if (const auto* strings = strings_of(items)) {
            if (item.type != CommandParameterType::string && item.type != CommandParameterType::enumeration &&
                item.type != CommandParameterType::object_id) {
                report("view_value", written.span,
                       "'" + name + "' is a list of strings; `" + argument.name + "` takes " + spelled(p, false) + ".");
                return std::nullopt;
            }
            for (const auto& text : *strings) made.items.push_back(*converted(ViewField(text), item));
        } else {
            if (item.type != CommandParameterType::record) {
                report("view_value", written.span,
                       "'" + name + "' is a list of records; `" + argument.name + "` takes " + spelled(p, false) + ".");
                return std::nullopt;
            }
            const auto& records = *records_of(items);
            const bool typed = typed_records(name) != nullptr;
            for (std::size_t i = 0; i < records.size(); ++i) {
                auto value = record_argument(records[i], item, "Record " + std::to_string(i) + " of '" + name + "'",
                                             written.span, typed);
                if (!value) return std::nullopt;
                made.items.push_back(std::move(*value));
            }
        }
        return CommandValue{std::move(made)};
    }
    // The arguments a call gives, each read now and checked against the parameter it names, with every required
    // parameter given.
    // The type the view's interface declares a command's parameter with, inside any optional<...>, or nothing.
    const TypeName* declared_type(std::string_view command, std::string_view parameter) const {
        for (const auto& requirement : tree.interface)
            if (requirement.kind == Requirement::Kind::command && !requirement.family && requirement.name == command &&
                requirement.parameters)
                for (const auto& declared : *requirement.parameters)
                    if (declared.name == parameter)
                        return declared.type.kind == TypeName::Kind::optional ? &declared.type.item.front()
                                                                              : &declared.type;
        return nullptr;
    }
    // A resource a call passes, as its identity: the file of an image or a font the file imports, such as
    // `images/tiles.png`, or the name of a font the host registered, which check_view, without a host, accepts.
    std::optional<std::string> resource_argument(const Property& argument, TypeName::Kind kind) {
        const auto& written = argument.value;
        const bool image = kind == TypeName::Kind::image;
        if (written.form == Written::Form::name && !local(written.text)) {
            const auto& imports = (image ? tree.images : tree.fonts)[modules.back()];
            if (const auto found = imports.find(written.text); found != imports.end()) return found->second.file;
            if (!image && (checking || bound.fonts_.contains(written.text) || fallback.fonts_.contains(written.text)))
                return written.text;
        }
        report("view_value", written.span,
               image ? "Give `" + argument.name +
                           "` an image the file imports, by its alias: `import image \"<file>\" as "
                           "<Alias>`."
                     : "Give `" + argument.name + "` a font the file imports or the host registered, by its name.");
        return std::nullopt;
    }
    std::optional<CommandArguments> command_arguments(const Written& call,
                                                      const std::vector<CommandParameter>& parameters) {
        using TK = TypeName::Kind;
        using P = CommandParameterType;
        CommandArguments made;
        bool valid = true;
        for (const auto& argument : *call.members) {
            const auto parameter = std::find_if(parameters.begin(), parameters.end(),
                                                [&](const CommandParameter& p) { return p.name == argument.name; });
            if (parameter == parameters.end()) {
                report("view_property", argument.span,
                       "'" + call.text + "' takes no parameter `" + argument.name + "`.");
                valid = false;
                continue;
            }
            if (made.contains(argument.name)) {
                report("view_property", argument.span, "Give `" + argument.name + "` once.");
                valid = false;
                continue;
            }
            if (const auto* type = declared_type(call.text, argument.name);
                type && (type->kind == TK::image || type->kind == TK::font)) {
                // The interface checked that the host takes the identity as a string or an object ID.
                if (const auto identity = resource_argument(argument, type->kind))
                    made.emplace(argument.name, parameter->type == P::object_id
                                                    ? CommandValue{CommandObjectId{*identity}}
                                                    : CommandValue{*identity});
                else
                    valid = false;
                continue;
            }
            if (parameter->type == P::list || parameter->type == P::record) {
                auto structured = structured_argument(argument, *parameter, call.text);
                if (structured)
                    made.emplace(argument.name, std::move(*structured));
                else
                    valid = false;
                continue;
            }
            const auto value = scalar(argument);
            if (!value) {
                valid = false;
                continue;
            }
            const auto* text = std::get_if<std::string>(&*value);
            const auto* number = std::get_if<double>(&*value);
            const auto* flag = std::get_if<bool>(&*value);
            std::optional<CommandValue> converted;
            switch (parameter->type) {
                case P::string:
                case P::enumeration:
                    if (text) converted = *text;
                    break;
                case P::object_id:
                    if (text) converted = CommandObjectId{*text};
                    break;
                case P::number:
                    if (number) converted = *number;
                    break;
                case P::boolean:
                    if (flag) converted = *flag;
                    break;
                case P::list:
                case P::record:
                    break;
            }
            if (!converted) {
                const char* const expected[] = {"a bool",   "a number", "a string", "a string",
                                                "a string", "a list",   "a record"};
                report("view_value", argument.value.span,
                       "Give `" + argument.name + "` " + expected[static_cast<int>(parameter->type)] + ", not " +
                           type_of(*value) + ".");
                valid = false;
                continue;
            }
            made.emplace(argument.name, std::move(*converted));
        }
        for (const auto& parameter : parameters)
            if (parameter.required && !parameter.default_value && !made.contains(parameter.name) &&
                !std::any_of(call.members->begin(), call.members->end(),
                             [&](const Property& argument) { return argument.name == parameter.name; })) {
                report("view_property", call.span, "'" + call.text + "' needs `" + parameter.name + "`.");
                valid = false;
            }
        if (!valid) return std::nullopt;
        return made;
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
    // Points, a share of the parent's content box written `50%`, or `min_content`, `max_content` or `fit_content`.
    std::optional<Dimension> size(const Property& property) {
        const auto& written = property.value;
        if (written.form == Written::Form::name)
            for (const auto& [word, value] : {std::pair{"min_content", Dimension::min_content()},
                                              std::pair{"max_content", Dimension::max_content()},
                                              std::pair{"fit_content", Dimension::fit_content()}})
                if (written.text == word) return value;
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
    // Grid tracks: `auto`, points or `<n>fr`, each also between limits as `clamp(<minimum>, <track>, <maximum>)`, as a
    // list of tracks, plain numbers or a bare `auto`.
    std::optional<std::vector<GridTrack>> tracks(const Property& property) {
        const auto& written = property.value;
        std::vector<GridTrack> made;
        if (written.form == Written::Form::tracks) {
            for (const auto& track : written.tracks) {
                if (track.kind != WrittenTrack::Kind::automatic && !(track.value > 0) &&
                    !(track.kind == WrittenTrack::Kind::points && track.value == 0)) {
                    report("view_value", track.span,
                           "Give a Grid track a positive `fr` share or points of at least 0.");
                    return std::nullopt;
                }
                if (!(track.minimum >= 0) || !(track.minimum <= track.maximum)) {
                    report("view_value", track.span,
                           "Give `clamp(` a minimum of at least 0 and a maximum of at least its minimum, or `none`.");
                    return std::nullopt;
                }
                auto& added =
                    made.emplace_back(track.kind == WrittenTrack::Kind::automatic ? GridTrack{}
                                      : track.kind == WrittenTrack::Kind::points  ? GridTrack::points(track.value)
                                                                                  : GridTrack::fraction(track.value));
                added.minimum = track.minimum;
                added.maximum = track.maximum;
            }
            return made;
        }
        if (written.form == Written::Form::numbers && !written.percent &&
            std::all_of(written.numbers.begin(), written.numbers.end(), [](float value) { return value >= 0; })) {
            for (const auto value : written.numbers) made.push_back(GridTrack::points(value));
            return made;
        }
        if (written.form == Written::Form::name && written.text == "auto") return std::vector<GridTrack>{GridTrack{}};
        report("view_value", written.span,
               "Give `" + property.name + "` Grid tracks: `auto`, points or `<n>fr`, such as auto 1fr 120.");
        return std::nullopt;
    }
    // One Grid track: `auto`, points or `<n>fr`.
    std::optional<GridTrack> track(const Property& property) {
        auto made = tracks(property);
        if (!made) return std::nullopt;
        if (made->size() == 1) return made->front();
        report("view_value", property.value.span, "Give `" + property.name + "` one Grid track.");
        return std::nullopt;
    }
    // The name a property a view wrote before it took its C++ name has now, as the end of a diagnostic.
    static std::string renamed(std::string_view name) {
        for (const auto& [old, now] : renamed_grid_properties)
            if (old == name) return " It is `" + std::string(now) + "` now, the name C++ gives it.";
        return {};
    }
    // One of the bare words a widget property's description lists, as "a, b or c".
    std::optional<std::string> word(const Property& property, std::string_view words) {
        const auto& written = property.value;
        if (written.form == Written::Form::name)
            for (std::size_t at = 0; at < words.size();) {
                auto end = words.find_first_of(", ", at);
                if (end == std::string_view::npos) end = words.size();
                const auto candidate = words.substr(at, end - at);
                if (candidate != "or" && candidate == written.text) return written.text;
                at = words.find_first_not_of(", ", end);
            }
        report("view_value", written.span, "Give `" + property.name + "` one of " + std::string(words) + ".");
        return std::nullopt;
    }
    // Edge lengths: one number, vertical and horizontal, or top, right, bottom and left, each at least 0.
    std::optional<Edges> edges(const Property& property) {
        const auto& written = property.value;
        const auto& n = written.numbers;
        if (written.form != Written::Form::numbers || written.percent ||
            (n.size() != 1 && n.size() != 2 && n.size() != 4)) {
            report("view_value", written.span,
                   "Give `" + property.name + "` one number, vertical and horizontal, or top, right, bottom and left.");
            return std::nullopt;
        }
        if (std::any_of(n.begin(), n.end(), [](float value) { return value < 0; })) {
            report("view_value", written.span, "Give `" + property.name + "` lengths of at least 0.");
            return std::nullopt;
        }
        return n.size() == 1   ? Edges{n[0], n[0], n[0], n[0]}
               : n.size() == 2 ? Edges{n[0], n[1], n[0], n[1]}
                               : Edges{n[0], n[1], n[2], n[3]};
    }
    // A maximum size: points, or a bare `none`, which leaves the size unbounded.
    std::optional<float> maximum(const Property& property) {
        if (property.value.form == Written::Form::name && property.value.text == "none" && !local("none"))
            return std::numeric_limits<float>::infinity();
        return number(property);
    }
    // An offset of a positioned box: points, negative allowed, or a bare `auto` for automatic placement.
    std::optional<std::optional<float>> offset(const Property& property) {
        if (property.value.form == Written::Form::name && property.value.text == "auto" && !local("auto"))
            return std::optional<float>{};
        if (const auto value = number(property)) return std::optional<float>{*value};
        return std::nullopt;
    }
    std::optional<Color> color(const Property& property) {
        if (property.value.form == Written::Form::color) return property.value.color;
        report("view_value", property.value.span, "Give `" + property.name + "` a color.");
        return std::nullopt;
    }
    // The host data a property names, of the C++ type T, read now; `type` names it, such as "Point host data".
    template<class T> std::optional<T> host_data(const Property& property, const char* type) {
        const auto* found = data(property, type);
        // A check knows a declared name but not its host data's C++ type, which it leaves unchecked.
        if (!found || checking) return std::nullopt;
        const auto& written = property.value;
        if (found->type != std::type_index(typeid(T))) {
            report("view_name", written.span,
                   "'" + written.text + "' is not " + std::string(type) + "; `" + property.name + "` reads it.");
            return std::nullopt;
        }
        try {
            return static_cast<const Value<T>*>(found->value.get())->read();
        } catch (const ReactiveError& error) {
            auto diagnostic = error.diagnostic();
            diagnostic.byte_offset = written.span.begin;
            diagnostic.source = DiagnosticSource{{file(), written.span}, DiagnosticOrigin::value};
            errors.push_back(std::move(diagnostic));
            return std::nullopt;
        }
    }
    // A point parameter: two numbers, or the name of Point host data.
    std::optional<Point> point(const Property& property) {
        const auto& written = property.value;
        if (written.form == Written::Form::numbers && written.numbers.size() == 2 && !written.percent)
            return Point{written.numbers[0], written.numbers[1]};
        if (written.form == Written::Form::name && passed_on(written.text, Reach::data))
            return host_data<Point>(property, "Point host data");
        report("view_value", written.span,
               "Give `" + property.name + "` a point: two numbers, such as `0.5 0.5`, or the name of Point host data.");
        return std::nullopt;
    }
    // A texture parameter: an image the file imports, which the host's images resolve to the handle its renderer
    // binds, or, in an element's own fill, the name of ImageHandle host data. A view checked without the host's
    // images resolves no image and checks only that the name is imported.
    std::optional<ImageHandle> texture(const Property& property) {
        const auto& written = property.value;
        if (written.form != Written::Form::name || !passed_on(written.text, Reach::data)) {
            report("view_value", written.span,
                   "Give `" + property.name +
                       "` an image the file imports with `import image \"<file>\" as "
                       "<Alias>`, or the name of ImageHandle host data.");
            return std::nullopt;
        }
        const auto& imports = tree.images[modules.back()];
        if (const auto import = imports.find(written.text); import != imports.end() && !local(written.text)) {
            ask_host();
            const auto& resolve = bound.images_ ? bound.images_ : fallback.images_;
            if (!resolve) {
                if (!checking)
                    report("view_import", import->second.span,
                           "Supply the view's images to import '" + import->second.file +
                               "', with ViewScope::images, LoadedView::images or Runtime::view_images.");
                return std::nullopt;
            }
            const auto image = resolve(import->second.file);
            if (!image)
                report("view_import", import->second.span, "The host has no image '" + import->second.file + "'.");
            return image;
        }
        if (styling) {
            report("view_value", written.span,
                   "A style's texture names an image the file imports; read ImageHandle host data in an element's "
                   "own fill instead.");
            return std::nullopt;
        }
        return host_data<ImageHandle>(property, "an imported image or ImageHandle host data");
    }
    // A color parameter: a color, a color state the view reads, or the name of Color host data.
    std::optional<Color> shader_color(const Property& property) {
        const auto& written = property.value;
        if (written.form == Written::Form::color) return written.color;
        if (const auto name = written.form == Written::Form::name ? scoped(written.text) : std::nullopt) {
            const auto& names = scope(*name);
            const auto state = names.states_.find(*name);
            if (state == names.states_.end() || !std::holds_alternative<Signal<HsvColor>>(state->second))
                return host_data<Color>(property, "a color state or Color host data");
            if (!reaches(*name, written.span, Reach::read)) return std::nullopt;
            try {
                return to_color(std::get<Signal<HsvColor>>(state->second).read());
            } catch (const ReactiveError& error) {
                auto diagnostic = error.diagnostic();
                diagnostic.byte_offset = written.span.begin;
                diagnostic.source = DiagnosticSource{{file(), written.span}, DiagnosticOrigin::value};
                errors.push_back(std::move(diagnostic));
                return std::nullopt;
            }
        }
        report("view_value", written.span,
               "Give `" + property.name + "` a color, a color state or the name of Color host data.");
        return std::nullopt;
    }
    // A shader instance, `<Alias> { <member>: <value> ... }`, names the shader the host resolves for the file's
    // import of that alias. Its members are values of the parameters the shader declares, each checked against the
    // declared parameter of its name, and the instance's own settings, which a shader cannot declare as parameters.
    // Every parameter the view leaves out takes the declaration's default. A view checked without a host resolves no
    // shader and checks only the alias.
    struct Instance {
        // What the instance gives an element: its background's fill, its shape or its layer's effect.
        std::string_view role;
        ShaderProfile profile_wanted; // fill_v1 stands for either fill profile.
        std::string_view field;       // The style field whose parameters a token binds.
        std::span<const std::string_view> settings;
        std::string_view settings_list; // The settings, in words, for a diagnostic.
    };
    static constexpr std::string_view fill_settings[] = {"time", "time_rate", "opacity", "fallback"};
    static constexpr std::string_view shape_settings[] = {"time",         "time_rate", "stroke",
                                                          "stroke_color", "glow",      "glow_color"};
    static constexpr Instance fill_instance{"fill", ShaderProfile::fill_v1, "background_procedural", fill_settings,
                                            "`time`, `time_rate`, `opacity` and `fallback`"};
    static constexpr Instance shape_instance{"shape", ShaderProfile::sdf_v1, "background_custom_shape", shape_settings,
                                             "`time`, `time_rate`, `stroke`, `stroke_color`, `glow` and `glow_color`"};
    static constexpr std::string_view effect_settings[] = {"time", "time_rate", "reach"};
    static constexpr Instance effect_instance{"layer effect", ShaderProfile::effect_v1, "effect", effect_settings,
                                              "`time`, `time_rate` and `reach`"};
    static bool setting(const Instance& instance, std::string_view name) {
        return std::find(instance.settings.begin(), instance.settings.end(), name) != instance.settings.end();
    }
    // A shader parameter a style gives a token: the token's default as the request's value, which the theme
    // variable of its name replaces through a binding of `<field>/parameters/<name>`.
    bool shader_token(const Instance& instance, const Property& member, const ShaderParameters& declared,
                      NamedShaderParameters& values) {
        if (!styling) {
            report("view_value", member.value.span,
                   "A style reads theme tokens; give this " + std::string(instance.role) +
                       " in a style and name it with `style:`.");
            return false;
        }
        const auto slot = setting(instance, member.name) ? std::nullopt : find_parameter(declared, member.name);
        const auto kind = slot ? std::optional(declared.parameters[*slot].kind) : std::nullopt;
        if (!kind || (*kind != ProceduralValueKind::number && *kind != ProceduralValueKind::color)) {
            report("view_value", member.value.span,
                   "Only a shader's number and color parameters and a fill's `fallback` take a token, not `" +
                       member.name + "`.");
            return false;
        }
        const auto type =
            *kind == ProceduralValueKind::number ? TokenDeclaration::Type::number : TokenDeclaration::Type::color;
        const auto before = bindings->size();
        if (!bind_token(member, std::string(instance.field) + "/parameters/" + member.name, type)) return false;
        const auto& given = *(*bindings)[before].variable.fallback;
        if (type == TokenDeclaration::Type::number)
            values.emplace(member.name, std::get<float>(given));
        else
            values.emplace(member.name, std::get<Color>(given));
        return true;
    }
    // The host-time track `animate <parameter> { <time>: <value> ... }` gives a declared number, point or color
    // parameter: 2 to 64 keyframes from 0s at increasing times, each value read as the parameter's own value is, with
    // `easing` between keys, linear unless given, and `repeat`, which loops with the last key's time as the period.
    std::optional<ShaderParameterTrack> track(const std::string& alias, const Property& member,
                                              const ShaderParameters& declared) {
        const auto& written = member.value;
        const SourceSpan target{written.span.begin, written.span.begin + written.text.size()};
        const auto slot = find_parameter(declared, written.text);
        if (!slot) {
            report("view_property", target, "'" + alias + "' declares no parameter '" + written.text + "' to animate.");
            return std::nullopt;
        }
        const auto kind = declared.parameters[*slot].kind;
        if (kind == ProceduralValueKind::texture) {
            report("view_value", target, "`" + written.text + "` is a texture parameter, which does not animate.");
            return std::nullopt;
        }
        ShaderParameterTrack made;
        bool valid = true;
        std::set<std::string, std::less<>> seen;
        for (const auto& entry : *written.members) {
            if (!entry.seconds) {
                if (!seen.insert(entry.name).second) {
                    report("view_property", entry.span, "Set `" + entry.name + "` once.");
                    valid = false;
                } else if (entry.name == "repeat") {
                    if (const auto value = word(entry, "true or false"))
                        made.repeat = *value == "true";
                    else
                        valid = false;
                } else if (entry.name == "easing") {
                    static constexpr std::array<std::string_view, 5> easings{"linear", "ease", "ease_in", "ease_out",
                                                                             "ease_in_out"};
                    if (const auto value = word(entry, "linear, ease, ease_in, ease_out or ease_in_out"))
                        made.easing =
                            static_cast<Easing>(std::find(easings.begin(), easings.end(), *value) - easings.begin());
                    else
                        valid = false;
                } else {
                    report("view_property", entry.span,
                           "An animation takes keyframes, such as `0s: 0.4`, `repeat` and `easing`, not `" +
                               entry.name + "`.");
                    valid = false;
                }
                continue;
            }
            const SourceSpan time{entry.span.begin, entry.span.begin + entry.name.size()};
            if (made.keyframes.empty() ? *entry.seconds != 0 : !(*entry.seconds > made.keyframes.back().time)) {
                report("view_value", time,
                       made.keyframes.empty() ? "Start an animation's keyframes at `0s`."
                                              : "Give each keyframe a later time than the one before.");
                valid = false;
            }
            const auto form = entry.value.form;
            if (form == Written::Form::token ||
                (styling &&
                 (form == Written::Form::name || form == Written::Form::expression || form == Written::Form::bind))) {
                report("view_value", entry.value.span,
                       form == Written::Form::token
                           ? "A keyframe's value is written out or read from the host, not a token."
                           : "A style's keyframe values are written out, such as `0.4` or `#FF0000`; read host values "
                             "in an element's own shader instead.");
                made.keyframes.push_back({*entry.seconds, {}});
                valid = false;
                continue;
            }
            std::optional<ProceduralValue> value;
            switch (kind) {
                case ProceduralValueKind::number:
                    if (const auto number = this->number(entry)) value = *number;
                    break;
                case ProceduralValueKind::point:
                    if (const auto point = this->point(entry)) value = *point;
                    break;
                case ProceduralValueKind::color:
                    if (const auto color = shader_color(entry)) value = *color;
                    break;
                case ProceduralValueKind::texture:
                    break;
            }
            if (!value) valid = false;
            made.keyframes.push_back({*entry.seconds, value.value_or(ProceduralValue{})});
        }
        if (made.keyframes.size() < 2 || made.keyframes.size() > max_shader_parameter_keyframes) {
            report("view_value", target, "Give the animation of `" + written.text + "` from 2 to 64 keyframes.");
            valid = false;
        }
        if (!valid) return std::nullopt;
        return made;
    }
    // What an instance requests: the shader's identity, its parameter values and their animations.
    struct Requested {
        std::string shader;
        NamedShaderParameters values;
        ShaderParameterAnimation animation;
    };
    // The shaped fill the host registered for this instance and the shader instance given with it, `shape` beside a
    // shader `background` or the other way round, among the same element's or style block's properties: its
    // declaration and the other instance's alias. No value without one, or when the host registered no such pair.
    struct Pair {
        ShapedFillDeclaration declaration;
        std::string partner;
    };
    std::optional<Pair> pair_of(const Instance& kind, const Property& property, const ViewShaders& resolve) {
        ask_host();
        if (kind.profile_wanted == ShaderProfile::effect_v1) return std::nullopt;
        const auto& pairs = bound.shaped_fills_ ? bound.shaped_fills_ : fallback.shaped_fills_;
        if (!pairs || !together) return std::nullopt;
        const bool shape = kind.profile_wanted == ShaderProfile::sdf_v1;
        const auto other = std::find_if(together->begin(), together->end(), [&](const Property& candidate) {
            return candidate.name == (shape ? "background" : "shape") && !candidate.event &&
                   candidate.value.form == Written::Form::shader;
        });
        if (other == together->end()) return std::nullopt;
        const auto& imports = tree.shaders[modules.back()];
        const auto mine = imports.find(property.value.text), theirs = imports.find(other->value.text);
        if (mine == imports.end() || theirs == imports.end()) return std::nullopt;
        const auto own = resolve(mine->second.file), partner = resolve(theirs->second.file);
        if (!own || !partner) return std::nullopt;
        auto declared = shape ? pairs(own->identity, partner->identity) : pairs(partner->identity, own->identity);
        if (!declared) return std::nullopt;
        return Pair{std::move(*declared), other->value.text};
    }
    // The shader and parameter values an instance requests, with `apply` taking each of its own settings; no value,
    // with each problem reported, when the instance is not valid. A parameter the instance animates but gives no
    // value takes its first keyframe's. An instance given with its pair's other instance is checked against the
    // pair's declaration.
    std::optional<Requested> instance(const Instance& kind, const Property& property,
                                      const std::function<bool(const Property&)>& apply) {
        const auto& written = property.value;
        const SourceSpan alias{written.span.begin, written.span.begin + written.text.size()};
        const auto& imports = tree.shaders[modules.back()];
        const auto import = imports.find(written.text);
        if (import == imports.end()) {
            report("view_name", alias,
                   "No shader is imported as '" + written.text +
                       "'; import one with `import shader \"<file>.slang\" as " + written.text + "`.");
            return std::nullopt;
        }
        ask_host();
        const auto& resolve = bound.shaders_ ? bound.shaders_ : fallback.shaders_;
        if (!resolve) {
            if (!checking)
                report("view_import", import->second.span,
                       "Supply the view's shaders to import '" + import->second.file +
                           "', with ViewScope::shaders, LoadedView::shaders or Runtime::view_shaders.");
            return std::nullopt;
        }
        const auto shader = resolve(import->second.file);
        if (!shader) {
            report("view_import", import->second.span, "The host has no shader '" + import->second.file + "'.");
            return std::nullopt;
        }
        const auto plain = [](ShaderProfile profile) {
            return profile == ShaderProfile::fill_texture_v1 ? ShaderProfile::fill_v1 : profile;
        };
        if (const auto given = plain(shader->parameters.profile); given != kind.profile_wanted) {
            const auto named = [](ShaderProfile profile) {
                return profile == ShaderProfile::sdf_v1      ? "a shape shader (sdf-v1)"
                       : profile == ShaderProfile::effect_v1 ? "an effect shader (effect-v1)"
                                                             : "a fill shader";
            };
            const auto property_of = [](ShaderProfile profile) {
                return profile == ShaderProfile::sdf_v1      ? "`shape`"
                       : profile == ShaderProfile::effect_v1 ? "`effect`"
                                                             : "`background`";
            };
            report("view_value", alias,
                   "'" + written.text + "' is " + named(given) + "; `" + property.name + "` takes " +
                       named(kind.profile_wanted) + ", and " + property_of(given) + " " + named(given) + ".");
            return std::nullopt;
        }
        const auto pair = pair_of(kind, property, resolve);
        const auto& declared = !pair                                          ? shader->parameters
                               : kind.profile_wanted == ShaderProfile::sdf_v1 ? pair->declaration.shape
                                                                              : pair->declaration.fill;
        // How diagnostics name the instance: in a pair, as the pair's artifact declares it.
        const auto named = "'" + written.text + "'" + (pair ? " in its shaped fill with '" + pair->partner + "'" : "");
        // The instance's own settings share the block with the parameters, so a shader cannot declare their names.
        for (const auto& parameter : declared.parameters)
            if (setting(kind, parameter.name)) {
                report("view_value", alias,
                       named + " declares a parameter `" + parameter.name + "`, a name a view gives the " +
                           std::string(kind.role) + " itself; give this " + std::string(kind.role) +
                           " in C++ or rename the parameter.");
                return std::nullopt;
            }
        bool valid = true;
        NamedShaderParameters values;
        ShaderParameterAnimation animation;
        std::set<std::string, std::less<>> seen, animated;
        for (const auto& member : *written.members) {
            if (member.value.form == Written::Form::animation) {
                if (!animated.insert(member.value.text).second) {
                    report("view_property", member.span, "Animate `" + member.value.text + "` once.");
                    valid = false;
                } else if (auto made = track(written.text, member, declared)) {
                    animation.emplace(member.value.text, std::move(*made));
                } else {
                    valid = false;
                }
                continue;
            }
            if (!seen.insert(member.name).second) {
                report("view_property", member.span, "Set `" + member.name + "` once.");
                valid = false;
                continue;
            }
            const auto form = member.value.form;
            if (form == Written::Form::token) {
                // A fill's fallback color reads a token through its own setting; parameters take one here.
                const bool fallback_token = styling && &kind == &fill_instance && member.name == "fallback";
                valid = (fallback_token ? apply(member) : shader_token(kind, member, declared, values)) && valid;
                continue;
            }
            // An imported image is written out too: the sheet resolves it once.
            const bool imported =
                form == Written::Form::name && tree.images[modules.back()].contains(member.value.text);
            if (styling && !imported &&
                (form == Written::Form::name || form == Written::Form::expression || form == Written::Form::bind)) {
                report("view_value", member.value.span,
                       "A style's shader values are written out, such as `0.4` or `#FF0000`; read host values in "
                       "an element's own " +
                           std::string(kind.role) + " instead.");
                valid = false;
                continue;
            }
            if (setting(kind, member.name)) {
                valid = apply(member) && valid;
                continue;
            }
            const auto slot = find_parameter(declared, member.name);
            if (!slot) {
                std::string names;
                for (const auto& parameter : declared.parameters)
                    names += (names.empty() ? "" : ", ") + ("`" + parameter.name + "`");
                report("view_property", member.span,
                       named + " declares no parameter '" + member.name + "'" +
                           (names.empty() ? std::string("; it declares none") : "; it declares " + names) + ", and a " +
                           std::string(kind.role) + " takes " + std::string(kind.settings_list) + ".");
                valid = false;
                continue;
            }
            std::optional<ProceduralValue> value;
            switch (declared.parameters[*slot].kind) {
                case ProceduralValueKind::number:
                    if (const auto number = this->number(member)) value = *number;
                    break;
                case ProceduralValueKind::point:
                    if (const auto point = this->point(member)) value = *point;
                    break;
                case ProceduralValueKind::color:
                    if (const auto color = shader_color(member)) value = *color;
                    break;
                case ProceduralValueKind::texture:
                    if (const auto image = texture(member)) value = *image;
                    break;
            }
            if (value)
                values.emplace(member.name, std::move(*value));
            else
                valid = false;
        }
        if (animation.size() > max_procedural_parameters) {
            report("view_value", alias, "Animate at most 16 of '" + written.text + "''s parameters.");
            valid = false;
        }
        for (const auto& parameter : declared.parameters) {
            if (seen.contains(parameter.name)) continue;
            if (const auto track = animation.find(parameter.name); track != animation.end()) {
                values.emplace(parameter.name, track->second.keyframes.front().value);
                continue;
            }
            if (animated.contains(parameter.name)) continue; // Its animation is reported.
            if (parameter.editor && parameter.editor->default_value) {
                values.emplace(parameter.name, *parameter.editor->default_value);
                continue;
            }
            report("view_value", alias,
                   "Give " + named + " a value for `" + parameter.name + "`, which declares no default.");
            valid = false;
        }
        if (!valid) return std::nullopt;
        return Requested{shader->identity, std::move(values), std::move(animation)};
    }
    // The procedural fill an instance on `background` requests, and the color or gradient painted where no backend
    // draws the shader: its time at host time 0, its shader seconds per host second (0 is a static fill), the
    // opacity that scales its alpha and its fallback, transparent unless given.
    struct ShaderFill {
        ProceduralFill request;
        std::variant<Color, Gradient> fallback;
    };
    std::optional<ShaderFill> shader_fill(const Property& property) {
        ShaderFill made;
        const auto apply = [&](const Property& member) {
            if (member.name == "fallback" && member.value.form == Written::Form::token) {
                // A color token binds the background color the fill declares, as `background: token(...)` does.
                const auto before = bindings->size();
                if (!bind_token(member, "background", TokenDeclaration::Type::color)) return false;
                made.fallback = std::get<Color>(*(*bindings)[before].variable.fallback);
                return true;
            }
            if (member.name == "fallback") {
                const auto value = paint(member);
                if (value) made.fallback = *value;
                return value.has_value();
            }
            const auto value = number(member);
            if (!value) return false;
            if (member.name == "opacity" && !(*value >= 0 && *value <= 1)) {
                report("view_value", member.value.span, "Give `opacity` a number from 0 to 1.");
                return false;
            }
            (member.name == "time"        ? made.request.time
             : member.name == "time_rate" ? made.request.time_rate
                                          : made.request.opacity) = *value;
            return true;
        };
        auto requested = instance(fill_instance, property, apply);
        if (!requested) return std::nullopt;
        made.request.shader = std::move(requested->shader);
        made.request.named_parameters = std::move(requested->values);
        made.request.parameter_animation = std::move(requested->animation);
        return made;
    }
    // The custom shape an instance on `shape` requests: its time at host time 0, its shader seconds per host second,
    // and the stroke centered on its contour and the glow outside it, each a width or radius of at least 0 given with
    // its color. Where no backend draws the shape, the element's own rounded rectangle is drawn.
    std::optional<CustomShape> shader_shape(const Property& property) {
        CustomShape made;
        std::optional<float> stroke, glow;
        std::optional<Color> stroke_color, glow_color;
        const Property* stroke_at = nullptr;
        const Property* glow_at = nullptr;
        const auto apply = [&](const Property& member) {
            const auto& name = member.name;
            if (name == "stroke_color" || name == "glow_color") {
                const auto value = shader_color(member);
                if (!value) return false;
                (name == "stroke_color" ? stroke_color : glow_color) = *value;
                (name == "stroke_color" ? stroke_at : glow_at) = &member;
                return true;
            }
            const auto value = number(member);
            if (!value) return false;
            if ((name == "stroke" || name == "glow") && !(*value >= 0)) {
                report("view_value", member.value.span, "Give `" + name + "` a number of at least 0.");
                return false;
            }
            if (name == "stroke" || name == "glow") {
                (name == "stroke" ? stroke : glow) = *value;
                (name == "stroke" ? stroke_at : glow_at) = &member;
            } else {
                (name == "time" ? made.time : made.time_rate) = *value;
            }
            return true;
        };
        auto requested = instance(shape_instance, property, apply);
        // A stroke or glow is given with both its extent and its color.
        bool paired = true;
        for (const auto& [extent, tint, at, word] :
             {std::tuple{stroke.has_value(), stroke_color.has_value(), stroke_at, "stroke"},
              std::tuple{glow.has_value(), glow_color.has_value(), glow_at, "glow"}})
            if (at && extent != tint) {
                report("view_value", at->span,
                       "Give `" + std::string(word) + "` and `" + word + "_color` together: the " +
                           (std::string_view(word) == "stroke" ? "stroke's width" : "glow's radius") +
                           " and its color.");
                paired = false;
            }
        if (!requested || !paired) return std::nullopt;
        made.shader = std::move(requested->shader);
        made.named_parameters = std::move(requested->values);
        made.parameter_animation = std::move(requested->animation);
        if (stroke) made.stroke = SdfStroke{*stroke, *stroke_color};
        if (glow) made.glow = SdfGlow{*glow, *glow_color};
        return made;
    }
    // The effect an instance on `effect` requests: its time at host time 0, its shader seconds per host second and how
    // far past the element it reaches. Where no backend draws it, the element shows as it is.
    std::optional<LayerEffect> shader_effect(const Property& property) {
        LayerEffect made;
        const auto apply = [&](const Property& member) {
            const auto value = number(member);
            if (!value) return false;
            if (member.name == "reach" && !(*value >= 0 && *value <= max_layer_effect_reach)) {
                report("view_value", member.value.span, "Give `reach` points from 0 to 256.");
                return false;
            }
            (member.name == "time" ? made.time : member.name == "time_rate" ? made.time_rate : made.reach) = *value;
            return true;
        };
        auto requested = instance(effect_instance, property, apply);
        if (!requested) return std::nullopt;
        made.shader = std::move(requested->shader);
        made.named_parameters = std::move(requested->values);
        made.parameter_animation = std::move(requested->animation);
        return made;
    }
    static const char* token_type(TokenDeclaration::Type type) {
        static const char* const names[] = {"a color", "a number",   "edges",   "a size",
                                            "a font",  "a gradient", "a shadow"};
        return names[static_cast<int>(type)];
    }
    // A token's value of its type, written as its default or by a theme; reports one of another type.
    std::optional<ThemeValue> token_value(TokenDeclaration::Type type, const Property& property) {
        const auto& written = property.value;
        switch (type) {
            case TokenDeclaration::Type::color:
                if (const auto made = color(property)) return ThemeValue{*made};
                break;
            case TokenDeclaration::Type::number:
                if (written.form == Written::Form::numbers && written.numbers.size() == 1 && !written.percent)
                    return ThemeValue{written.numbers.front()};
                report("view_value", written.span, "Give the number token `" + property.name + "` one number.");
                break;
            case TokenDeclaration::Type::edges:
                if (const auto made = edges(property)) return ThemeValue{*made};
                break;
            case TokenDeclaration::Type::size:
                if (const auto made = size(property)) return ThemeValue{*made};
                break;
            case TokenDeclaration::Type::font:
                // A font the host registered or the file imports; check_view, without a host, leaves it unread.
                if (const auto name = identifier(property))
                    if (const auto made = font(*name, written.span)) return ThemeValue{*made};
                break;
            case TokenDeclaration::Type::gradient:
                if (written.form == Written::Form::gradient) {
                    if (auto made = gradient(*written.gradient, "token"))
                        return ThemeValue{std::optional<Gradient>{std::move(*made)}};
                    break;
                }
                report("view_value", written.span,
                       "Give the gradient token `" + property.name +
                           "` a gradient: linear(...), radial(...) or conic(...).");
                break;
            case TokenDeclaration::Type::shadow:
                if (const auto made = shadow(property)) return ThemeValue{*made};
                break;
        }
        return std::nullopt;
    }
    // Checks each token's default against its type, in the token's own file.
    void tokens() {
        const auto outer = modules;
        for (const auto& token : tree.tokens) {
            modules = {token.module};
            token_values[&token] = token_value(token.type, {token.name, false, token.value, token.span});
        }
        modules = outer;
    }
    // The type of a token a theme names: one the theme's file declares or imports, or one the widget looks read, which
    // needs no declaration. Reports a name of neither, and a declaration that gives a widget token another type.
    std::optional<TokenDeclaration::Type> theme_token(const std::string& name, SourceSpan span) {
        using T = TokenDeclaration::Type;
        const auto& visible = tree.visible_tokens[modules.back()];
        const auto found = visible.find(name);
        const auto widget = find_widget_token(name);
        if (!widget) {
            if (found != visible.end()) return found->second->type;
            report("view_name", span,
                   "No token named '" + name +
                       "' is declared in this file or a file it imports, and no widget look reads one.");
            return std::nullopt;
        }
        const auto value = default_token_value(*widget);
        const auto type = std::holds_alternative<Color>(value)                      ? T::color
                          : std::holds_alternative<Edges>(value)                    ? T::edges
                          : std::holds_alternative<std::optional<BoxShadow>>(value) ? T::shadow
                                                                                    : T::number;
        if (found == visible.end() || found->second->type == type) return type;
        report("view_value", span,
               "'" + name + "' is declared as " + token_type(found->second->type) +
                   " token, but widget looks read it as " + token_type(type) + "; declare it under another name.");
        return std::nullopt;
    }
    // The theme a declaration makes: the palette it starts from, then its values. Needs tokens().
    Theme theme(const ThemeDeclaration& declared) {
        const auto outer = std::exchange(modules, {declared.module});
        auto made = declared.base == "dark" ? dark_theme() : default_theme();
        const auto set = [&](const std::string& name, std::variant<ThemeValue, ThemeReference> value) {
            const auto found = std::find_if(made.variables.begin(), made.variables.end(),
                                            [&](const ThemeVariable& variable) { return variable.name == name; });
            if (found != made.variables.end())
                found->value = std::move(value);
            else
                made.variables.push_back({name, std::move(value)});
        };
        const auto before = errors.size();
        std::set<std::string, std::less<>> seen;
        std::map<std::string_view, const Property*> aliases;
        for (const auto& property : declared.values) {
            const auto type = theme_token(property.name, property.span);
            if (!type) continue;
            if (!seen.insert(property.name).second) {
                report("view_property", property.span, "Set `" + property.name + "` once.");
                continue;
            }
            const auto& written = property.value;
            if (written.form == Written::Form::token) {
                const auto target = theme_token(written.text, written.span);
                if (!target) continue;
                if (*target != *type) {
                    report("view_value", written.span,
                           "'" + written.text + "' is " + token_type(*target) + " token; `" + property.name + "` is " +
                               token_type(*type) + " token.");
                    continue;
                }
                aliases.emplace(property.name, &property);
                // A token the theme leaves out keeps its declared default.
                ThemeReference reference{written.text, std::nullopt};
                const auto& visible = tree.visible_tokens[modules.back()];
                if (const auto found = visible.find(written.text); found != visible.end())
                    if (const auto value = token_values.find(found->second); value != token_values.end())
                        reference.fallback = value->second;
                set(property.name, std::move(reference));
                continue;
            }
            const auto value = token_value(*type, property);
            if (!value) continue;
            // What the resolver would reject, such as a negative radius, is reported here, where it is written.
            const auto problems = validate(Theme{{{property.name, *value}}, {}});
            for (const auto& problem : problems) report("view_value", written.span, problem.message);
            if (problems.empty()) set(property.name, *value);
        }
        // Each cycle of aliases is reported once, at the first of its tokens the theme sets.
        std::set<std::string_view> cyclic;
        for (const auto& property : declared.values) {
            std::vector<std::string_view> path;
            auto at = aliases.find(property.name);
            while (at != aliases.end() && path.size() < aliases.size()) {
                path.push_back(at->first);
                at = aliases.find(at->second->value.text);
                if (at != aliases.end() && at->first == property.name) {
                    if (!cyclic.contains(property.name))
                        report("theme_cycle", property.value.span,
                               "'" + property.name +
                                   "' takes its value from itself; give one token of the cycle a "
                                   "value.");
                    cyclic.insert(path.begin(), path.end());
                    break;
                }
            }
        }
        // Bounds the whole theme must keep, such as how many variables it holds.
        if (errors.size() == before && !checking)
            for (const auto& problem : validate(made)) report("view_value", declared.name_span, problem.message);
        modules = outer;
        return made;
    }
    // Checks every theme the view's files declare. Needs tokens().
    void themes() {
        for (const auto& declared : tree.themes) (void)theme(declared);
    }
    // Binds the field to the token `token(<name>)` names, of the type the field takes, with the token's default as
    // the fallback where the host's theme has no variable of the name; false when it cannot.
    bool bind_token(const Property& property, std::string field, TokenDeclaration::Type expected,
                    std::string_view takes = {}) {
        const auto& written = property.value;
        const auto& visible = tree.visible_tokens[modules.back()];
        const auto found = visible.find(written.text);
        if (found == visible.end()) {
            report("view_name", written.span,
                   "No token named '" + written.text + "' is declared in this file or a file it imports.");
            return false;
        }
        const auto& token = *found->second;
        if (token.type != expected) {
            report("view_value", written.span,
                   "'" + token.name + "' is " + token_type(token.type) + " token; `" + property.name + "` takes " +
                       (takes.empty() ? std::string(token_type(expected)) : std::string(takes)) + ".");
            return false;
        }
        const auto value = token_values.find(&token);
        if (value == token_values.end() || !value->second) return false; // Its default is reported at the token.
        if (bindings) bindings->push_back({std::move(field), {token.name, *value->second}});
        return true;
    }
    // The fields, each with the token type it takes, that a style property can bind to a token: a background and the
    // color of a border or an outline take a color or a gradient, every other property one type.
    static std::vector<std::pair<std::string_view, TokenDeclaration::Type>> token_fields(std::string_view name) {
        using T = TokenDeclaration::Type;
        static constexpr std::array<std::tuple<std::string_view, std::string_view, T>, 22> fields{{
            {"background", "background", T::color},
            {"background", "background_gradient", T::gradient},
            {"color", "color", T::color},
            {"border_color", "border_color", T::color},
            {"border_color", "border_gradient", T::gradient},
            {"gap", "gap", T::number},
            {"corner_radius", "corner_radius", T::number},
            {"grow", "grow", T::number},
            {"font_size", "text/size", T::number},
            {"letter_spacing", "text/letter_spacing", T::number},
            {"padding", "padding", T::edges},
            {"margin", "margin", T::edges},
            {"border", "border", T::edges},
            {"width", "width", T::size},
            {"height", "height", T::size},
            {"font", "text/font", T::font},
            {"outline_color", "outline/color", T::color},
            {"outline_color", "outline/gradient", T::gradient},
            {"outline_width", "outline/width", T::number},
            {"outline_offset", "outline/offset", T::number},
            {"box_shadow", "box_shadow", T::shadow},
            {"mask", "mask", T::gradient},
        }};
        std::vector<std::pair<std::string_view, T>> made;
        for (const auto& [property, field, type] : fields)
            if (property == name) made.emplace_back(field, type);
        return made;
    }
    // Binds a style's property to the token `token(<name>)` names, in the field that takes the token's type; false
    // when the property takes no token. A background declares the element's whole fill, as a written one does, so a
    // color token clears the gradient and the shader fill, and a gradient token the color and the shader fill; a
    // border's color and gradient clear each other.
    bool token_property(const Property& property, StyleDeclarations& style) {
        using T = TokenDeclaration::Type;
        const auto fields = token_fields(property.name);
        if (fields.empty()) return false;
        const auto& visible = tree.visible_tokens[modules.back()];
        const auto found = visible.find(property.value.text);
        auto chosen = fields.front();
        if (found != visible.end())
            for (const auto& field : fields)
                if (field.second == found->second->type) chosen = field;
        const auto takes = fields.size() > 1 ? "a color or a gradient" : std::string_view{};
        if (!bind_token(property, std::string(chosen.first), chosen.second, takes) || fields.size() == 1) return true;
        if (property.name == "outline_color") return true; // An outline starts without either.
        if (property.name == "border_color") {
            if (chosen.second == T::gradient)
                style.border_color = Color{};
            else
                style.border_gradient = std::optional<Gradient>{};
            return true;
        }
        if (chosen.second == T::gradient)
            style.background = Color{};
        else
            style.background_gradient = std::optional<Gradient>{};
        style.background_procedural = std::optional<ProceduralFill>{};
        return true;
    }
    // A shadow, `shadow(...)`, or none.
    std::optional<std::optional<BoxShadow>> shadow(const Property& property) {
        if (property.value.form == Written::Form::shadow) return std::optional<BoxShadow>{property.value.shadow};
        if (property.value.form == Written::Form::name && property.value.text == "none")
            return std::optional<BoxShadow>{};
        report("view_value", property.value.span,
               "Give `" + property.name + "` `shadow(<x> <y>, <softness>, <color>)` or `none`.");
        return std::nullopt;
    }
    // A gradient with its values read now and checked. `shared` names what holds it, a style or a token, where it is
    // made once for every element and so written out.
    std::optional<Gradient> gradient(const WrittenGradient& written, const char* shared) {
        bool valid = true;
        const auto literal = [&](const Property& value) {
            if (!shared || value.value.form == Written::Form::numbers || value.value.form == Written::Form::color)
                return true;
            report("view_value", value.span,
                   "A " + std::string(shared) +
                       "'s gradient is written out, such as `0.4` or `#FF0000`; read values in an element's own "
                       "property instead.");
            return false;
        };
        const auto read = [&](const Property& value) {
            const auto made = literal(value) ? number(value) : std::nullopt;
            valid = valid && made;
            return made;
        };
        const auto fail = [&](SourceSpan span, const char* message) {
            report("view_value", span, message);
            valid = false;
        };
        // A pair of numbers, x and y, as fractions of the border box; none while either is unknown.
        const auto pair = [&](std::size_t first) -> std::optional<Point> {
            const auto x = read(written.numbers[first]), y = read(written.numbers[first + 1]);
            if (!x || !y) return std::nullopt;
            return Point{*x, *y};
        };
        const auto span = [&](std::size_t first) {
            return SourceSpan{written.numbers[first].span.begin, written.numbers[first + 1].span.end};
        };
        const auto unit = [](float value) { return value >= 0 && value <= 1; };
        const auto within = [&](const std::optional<Point>& point, std::size_t first) {
            if (point && !(unit(point->x) && unit(point->y)))
                fail(span(first), "Keep a gradient's point within the box: x and y from 0 to 1.");
        };
        Gradient made;
        const auto first = pair(0);
        within(first, 0);
        if (written.kind == WrittenGradient::Kind::linear) {
            const auto end = pair(2);
            within(end, 2);
            if (first && end && *end == *first) fail(span(2), "Give a linear gradient two distinct points.");
            made = LinearGradient{first.value_or(Point{}), end.value_or(Point{}), {}, {}, {}};
        } else if (written.kind == WrittenGradient::Kind::radial) {
            const auto radius = pair(2);
            if (radius && !(radius->x > 0 && radius->y > 0))
                fail(span(2), "Give a radial gradient radii greater than 0.");
            made = RadialGradient{first.value_or(Point{}), radius ? Size{radius->x, radius->y} : Size{}, {}, {}, {}};
        } else {
            made = ConicGradient{first.value_or(Point{}), read(written.numbers[2]).value_or(0.f), {}, {}, {}};
        }
        std::vector<GradientStop> stops;
        float reached = 0; // The highest offset known so far, which a later stop's cannot be below.
        for (std::size_t i = 0; i < written.stops.size(); ++i) {
            const auto& stop = written.stops[i];
            const auto color = literal(stop.color) ? shader_color(stop.color) : std::nullopt;
            valid = valid && color;
            float offset = static_cast<float>(i) / static_cast<float>(written.stops.size() - 1);
            if (stop.offset) {
                const auto given = read(*stop.offset);
                if (given && !unit(*given))
                    fail(stop.offset->span, "Write a stop's offset as a number from 0 to 1.");
                else if (given && *given < reached)
                    fail(stop.offset->span, "Give each stop an offset no lower than the one before.");
                else if (given)
                    reached = *given;
                offset = given.value_or(0.f);
            }
            stops.push_back({offset, color.value_or(Color{})});
        }
        if (!valid) return std::nullopt;
        std::visit(
            [&](auto& gradient) {
                // Two stops at the ends are the two-color shorthand.
                if (stops.size() == 2 && stops[0].offset == 0 && stops[1].offset == 1) {
                    gradient.start_color = stops[0].color;
                    gradient.end_color = stops[1].color;
                } else {
                    gradient.stops = std::move(stops);
                }
            },
            made);
        return made;
    }
    // A color or a gradient: `linear(...)`, `radial(...)` or `conic(...)`.
    std::optional<std::variant<Color, Gradient>> paint(const Property& property) {
        if (property.value.form == Written::Form::gradient) {
            if (auto made = gradient(*property.value.gradient, styling ? "style" : nullptr)) return std::move(*made);
            return std::nullopt;
        }
        if (property.value.form == Written::Form::color) return property.value.color;
        report("view_value", property.value.span,
               "Give `" + property.name + "` a color or a gradient: linear(...), radial(...) or conic(...).");
        return std::nullopt;
    }
    // A background's whole paint, as the C++ fill modifier declares it: a color, a gradient, or an imported shader's
    // procedural fill with the color or gradient it paints where no backend draws the shader, transparent unless
    // given. Declaring one kind clears the others, so a state that gives a color hides a base rule's gradient.
    void background(const Property& property, StyleDeclarations& style) {
        const auto painted = [&](const std::variant<Color, Gradient>& paint, std::optional<ProceduralFill> shader) {
            const auto* gradient = std::get_if<Gradient>(&paint);
            style.background = gradient ? Color{} : std::get<Color>(paint);
            style.background_gradient = gradient ? std::optional<Gradient>{*gradient} : std::optional<Gradient>{};
            style.background_procedural = std::move(shader);
        };
        if (property.value.form != Written::Form::shader) {
            if (const auto value = paint(property)) painted(*value, std::nullopt);
            return;
        }
        if (checking) fallback_given(property);
        if (auto fill = shader_fill(property)) painted(fill->fallback, std::move(fill->request));
    }
    // Reports, as a warning, a fill that gives no fallback or a transparent one: where no backend draws its shader,
    // such as the CPU reference, snapshots and a host without the artifact, the fill paints nothing.
    void fallback_given(const Property& property) {
        const auto& members = *property.value.members;
        const auto given = std::find_if(members.begin(), members.end(),
                                        [](const Property& member) { return member.name == "fallback"; });
        if (given != members.end() && !(given->value.form == Written::Form::color && given->value.color.a == 0)) return;
        const auto& written = property.value;
        report("shader_fallback", {written.span.begin, written.span.begin + written.text.size()},
               "'" + written.text +
                   "' gives no fallback, so where no backend draws the shader, such as the CPU reference, the "
                   "background is transparent; give it `fallback: <color>`.");
        errors.back().severity = Severity::warning;
    }
    // A shape: an imported shape shader's custom shape, which a fill paints inside. Where no backend draws it, the
    // element's own rounded rectangle is drawn, so `corner_radius` gives its fallback.
    void shape(const Property& property, StyleDeclarations& style) {
        if (property.value.form != Written::Form::shader) {
            report("view_value", property.value.span,
                   "Give `shape` a shape shader's instance: `<Alias> { <parameter>: <value> ... }`.");
            return;
        }
        if (auto made = shader_shape(property))
            style.background_custom_shape = std::optional<CustomShape>{std::move(*made)};
    }
    // The outline the element declares, made from the default 1-unit ring when it declares none yet, so
    // `outline_color`, `outline_width` and `outline_offset` each set one field of it.
    static Outline& outline(StyleDeclarations& style) {
        if (!style.outline || !*style.outline) style.outline = std::optional<Outline>{Outline{}};
        return **style.outline;
    }
    // Applies a property every element takes; false when it is not one.
    bool common(const Property& property, Props& props) {
        auto& style = props.style;
        const auto& name = property.name;
        if (property.value.form == Written::Form::token && name != "id" && name != "classes" && name != "font_role" &&
            !styling) {
            report("view_value", property.value.span,
                   "A style reads theme tokens; give `" + name + ": " + "token(" + property.value.text +
                       ")` in a style and name it with `style:`.");
            return true;
        }
        if (name == "id") {
            if (auto value = identifier(property)) props.id = qualified(std::move(*value));
        } else if (name == "classes") {
            if (property.value.form == Written::Form::string)
                props.classes = property.value.strings;
            else
                report("view_value", property.value.span, "Give `classes` one or more strings.");
        } else if (name == "padding") {
            if (const auto value = edges(property)) style.padding = *value;
        } else if (name == "margin") {
            if (const auto value = edges(property)) style.margin = *value;
        } else if (name == "border") {
            if (const auto value = edges(property)) style.border = *value;
        } else if (name == "gap") {
            if (const auto value = number(property)) style.gap = *value;
        } else if (name == "width") {
            if (const auto value = size(property)) style.width = *value;
        } else if (name == "height") {
            if (const auto value = size(property)) style.height = *value;
        } else if (name == "aspect_ratio") {
            if (const auto value = number(property)) style.aspect_ratio = *value;
        } else if (name == "grow") {
            if (const auto value = number(property)) style.grow = *value;
        } else if (name == "shrink") {
            if (const auto value = number(property)) style.shrink = *value;
        } else if (name == "min_width" || name == "min_height") {
            if (const auto value = number(property))
                (name == "min_width" ? style.min_width : style.min_height) = *value;
        } else if (name == "max_width" || name == "max_height") {
            if (const auto value = maximum(property))
                (name == "max_width" ? style.max_width : style.max_height) = *value;
        } else if (name == "display") {
            if (const auto value = keyword(property, display_words)) style.display = *value;
        } else if (name == "direction") {
            if (const auto value = keyword(property, direction_words)) style.direction = *value;
        } else if (name == "flex_wrap") {
            if (const auto value = keyword(property, flex_wrap_words)) style.flex_wrap = *value;
        } else if (name == "align_content") {
            if (const auto value = keyword(property, align_content_words)) style.align_content = *value;
        } else if (name == "grid_columns" || name == "grid_rows") {
            if (auto value = tracks(property)) (name == "grid_columns" ? style.grid_columns : style.grid_rows) = *value;
        } else if (name == "grid_auto_rows" || name == "grid_auto_columns" || name == "grid_fill_columns") {
            if (const auto value = track(property))
                (name == "grid_auto_rows"      ? style.grid_auto_rows
                 : name == "grid_auto_columns" ? style.grid_auto_columns
                                               : style.grid_fill_columns) = *value;
        } else if (name == "grid_auto_flow") {
            if (const auto value = keyword(property, flow_words)) style.grid_auto_flow = *value;
        } else if (name == "column_gap" || name == "row_gap") {
            if (const auto value = number(property)) (name == "column_gap" ? style.column_gap : style.row_gap) = *value;
        } else if (name == "justify") {
            if (const auto value = keyword(property, justify_words)) style.justify = *value;
        } else if (name == "align") {
            if (const auto value = keyword(property, align_words)) style.align = *value;
        } else if (name == "align_self") {
            if (const auto value = keyword(property, align_self_words)) style.align_self = *value;
        } else if (name == "font") {
            if (auto value = identifier(property))
                if (const auto found = font(*value, property.value.span)) style.text.font = *found;
        } else if (name == "font_size") {
            if (const auto value = number(property)) style.text.size = *value;
        } else if (name == "letter_spacing") {
            if (const auto value = number(property)) style.text.letter_spacing = *value;
        } else if (name == "font_role") {
            if (const auto value = keyword(property, font_role_words)) props.font_role = *value;
        } else if (name == "text_overflow") {
            if (const auto value = keyword(property, text_overflow_words)) style.text_overflow = *value;
        } else if (name == "grid_column" || name == "grid_row") {
            if (const auto value = whole(property)) {
                if (*value < 0 || *value > 255)
                    report("view_value", property.value.span, "Give `" + name + "` a whole number from 0 to 255.");
                else
                    (name == "grid_column" ? style.grid_column : style.grid_row) = static_cast<std::uint16_t>(*value);
            }
        } else if (name == "grid_column_span" || name == "grid_row_span") {
            if (const auto value = whole(property)) {
                if (*value < 1 || *value > 256)
                    report("view_value", property.value.span, "Give `" + name + "` a whole number from 1 to 256.");
                else
                    (name == "grid_column_span" ? style.grid_column_span : style.grid_row_span) =
                        static_cast<std::uint16_t>(*value);
            }
        } else if (name == "grid_horizontal") {
            if (const auto value = keyword(property, cell_words)) style.grid_horizontal = *value;
        } else if (name == "grid_vertical") {
            if (const auto value = keyword(property, cell_words)) style.grid_vertical = *value;
        } else if (name == "stack_horizontal") {
            if (const auto value = keyword(property, cell_words)) style.stack_horizontal = *value;
        } else if (name == "stack_vertical") {
            if (const auto value = keyword(property, cell_words)) style.stack_vertical = *value;
        } else if (name == "background") {
            background(property, style);
        } else if (name == "shape") {
            shape(property, style);
        } else if (name == "color") {
            if (const auto value = color(property)) style.color = *value;
        } else if (name == "border_color") {
            // Either clears the other, so a state's color hides a base rule's gradient.
            if (const auto value = paint(property)) {
                const auto* gradient = std::get_if<Gradient>(&*value);
                style.border_color = gradient ? Color{} : std::get<Color>(*value);
                style.border_gradient = gradient ? std::optional<Gradient>{*gradient} : std::optional<Gradient>{};
            }
        } else if (name == "outline_color") {
            if (const auto value = paint(property)) {
                const auto* gradient = std::get_if<Gradient>(&*value);
                outline(style).color = gradient ? Color{} : std::get<Color>(*value);
                outline(style).gradient = gradient ? std::optional<Gradient>{*gradient} : std::nullopt;
            }
        } else if (name == "box_shadow") {
            if (const auto value = shadow(property)) style.box_shadow = *value;
        } else if (name == "outline_width" || name == "outline_offset") {
            if (const auto value = number(property)) {
                if (*value < 0)
                    report("view_value", property.value.span, "Give `" + name + "` points of at least 0.");
                else
                    (name == "outline_width" ? outline(style).width : outline(style).offset) = *value;
            }
        } else if (name == "corner_radius") {
            if (const auto value = number(property)) {
                if (*value < 0)
                    report("view_value", property.value.span, "Give `corner_radius` points of at least 0.");
                else
                    style.corner_radius = *value;
            }
        } else if (name == "antialias") {
            if (const auto value = typed<bool>(property, "a bool")) style.background_antialias = *value;
        } else if (name == "opacity") {
            if (const auto value = number(property)) {
                if (!(*value >= 0 && *value <= 1))
                    report("view_value", property.value.span, "Give `opacity` a number from 0 to 1.");
                else
                    style.opacity = *value;
            }
        } else if (name == "composition") {
            if (const auto value = keyword(property, composition_words)) style.composition = *value;
        } else if (name == "backdrop_blur") {
            if (const auto value = number(property)) {
                if (!(*value >= 0 && *value <= max_backdrop_blur_radius))
                    report("view_value", property.value.span, "Give `backdrop_blur` a radius from 0 to 64 points.");
                else
                    style.backdrop_blur = *value;
            }
        } else if (name == "blur") {
            if (const auto value = number(property)) {
                if (!(*value >= 0 && *value <= max_blur_radius))
                    report("view_value", property.value.span, "Give `blur` a radius from 0 to 64 points.");
                else
                    style.blur = *value;
            }
        } else if (name == "effect") {
            if (property.value.form == Written::Form::name && property.value.text == "none") {
                style.effect = std::optional<LayerEffect>{};
            } else if (property.value.form != Written::Form::shader) {
                report("view_value", property.value.span,
                       "Give `effect` an effect shader's instance, `<Alias> { <parameter>: <value> ... }`, or `none`.");
            } else if (auto made = shader_effect(property)) {
                style.effect = std::optional<LayerEffect>{std::move(*made)};
            }
        } else if (name == "overflow") {
            if (const auto value = keyword(property, overflow_words)) style.overflow = *value;
        } else if (name == "clip_shape") {
            if (const auto value = keyword(property, clip_shape_words)) style.clip_shape = *value;
        } else if (name == "mask") {
            const auto& written = property.value;
            if (written.form == Written::Form::gradient) {
                if (auto made = gradient(*written.gradient, styling ? "style" : nullptr))
                    style.mask = std::optional<Gradient>{std::move(*made)};
            } else if (written.form == Written::Form::name && written.text == "none") {
                style.mask = std::optional<Gradient>{};
            } else {
                report("view_value", written.span,
                       "Give `mask` a gradient, linear(...), radial(...) or conic(...), or `none`.");
            }
        } else if (name == "color_matrix") {
            const auto& written = property.value;
            std::optional<ColorMatrix> made;
            if (written.form == Written::Form::matrix) {
                made = written.matrix;
            } else if (written.form == Written::Form::numbers && written.numbers.size() == 12 && !written.percent) {
                std::ranges::copy(written.numbers, made.emplace().values.begin());
            } else if (written.form == Written::Form::name && written.text == "none") {
                style.color_matrix = std::optional<ColorMatrix>{};
                return true;
            }
            if (made &&
                std::ranges::all_of(made->values, [](float v) { return std::abs(v) <= max_color_matrix_value; }))
                style.color_matrix = made;
            else
                report("view_value", written.span,
                       "Give `color_matrix` saturation(<amount>) or brightness(<amount>), one or more in order, twelve "
                       "numbers from -16 to 16, or `none`.");
        } else if (name == "transition" || name == "child_presence") {
            if (property.value.form != Written::Form::timings)
                report("view_value", property.value.span,
                       "Give `" + name + "` a block of timings: " +
                           (name == "transition" ? "`transition { <field>: <time> ... }`."
                                                 : "`child_presence { enter: <time>  exit: <time> }`."));
            else if (name == "transition") {
                if (auto made = transition(property)) style.transition = std::move(*made);
            } else if (auto made = child_presence(property)) {
                style.child_presence = std::move(*made);
            }
        } else if (name == "position") {
            if (const auto value = keyword(property, position_words)) style.position = *value;
        } else if (name == "containing") {
            if (const auto value = keyword(property, containing_words)) style.containing = *value;
        } else if (name == "positioned") {
            if (const auto value = typed<bool>(property, "a bool")) style.positioned = *value;
        } else if (name == "z_index") {
            if (const auto value = whole(property)) style.z_index = *value;
        } else if (name == "left" || name == "top" || name == "right" || name == "bottom") {
            if (const auto value = offset(property))
                (name == "left"    ? style.left
                 : name == "top"   ? style.top
                 : name == "right" ? style.right
                                   : style.bottom) = *value;
        } else {
            return false;
        }
        return true;
    }

    // One `width_layout { ... }` block: a WidthLayout, its range and the fields it replaces named as C++ names them,
    // such as `width_layout { below: 600  direction: column }`.
    std::optional<WidthLayout> width_layout(const Node& block) {
        static constexpr std::array<std::string_view, 11> fields{
            "display", "direction",  "flex_wrap", "align_content", "justify",          "align",
            "gap",     "column_gap", "row_gap",   "grid_columns",  "grid_fill_columns"};
        WidthLayout made;
        Props props;
        bool valid = true;
        if (!block.children.empty()) {
            report("view_property", block.children.front().span,
                   "A width layout rearranges its element's children and holds none of its own.");
            valid = false;
        }
        std::set<std::string, std::less<>> seen;
        const auto* outer = std::exchange(together, &block.properties);
        for (const auto& property : block.properties) {
            const auto& name = property.name;
            const auto before = errors.size();
            if (property.event || !seen.insert(name).second) {
                report("view_property", property.span, "Set `" + name + "` once in a width layout.");
            } else if (property.value.form == Written::Form::token) {
                report("view_value", property.value.span, "A width layout takes no token; write `" + name + "` out.");
            } else if (name == "at_least") {
                if (const auto value = number(property)) made.at_least = *value;
            } else if (name == "below") {
                if (property.value.form == Written::Form::name && property.value.text == "none" && !local("none"))
                    made.below = std::numeric_limits<float>::infinity();
                else if (const auto value = number(property))
                    made.below = *value;
            } else if (std::find(fields.begin(), fields.end(), name) != fields.end()) {
                common(property, props);
            } else {
                report("view_property", property.span,
                       "A width layout takes `at_least`, `below` and the fields it replaces: `display`, `direction`, "
                       "`flex_wrap`, `align_content`, `justify`, `align`, `gap`, `column_gap`, `row_gap`, "
                       "`grid_columns` and `grid_fill_columns`; not `" +
                           name + "`.");
            }
            if (errors.size() != before) valid = false;
        }
        together = outer;
        const SourceSpan at{block.span.begin, block.span.begin + block.kind.size()};
        if (valid && !(made.at_least >= 0 && std::isfinite(made.at_least))) {
            report("view_value", at, "Give a width layout's `at_least` points of at least 0.");
            valid = false;
        } else if (valid && !(made.below > made.at_least)) {
            report("view_value", at, "Give a width layout a `below` above its `at_least`, or leave it out.");
            valid = false;
        }
        const auto& style = props.style;
        if (valid && style.display == Display::none) {
            report("view_value", at, "A width layout's `display` is flex, stack or grid, not none.");
            valid = false;
        }
        if (!valid) return std::nullopt;
        made.display = style.display;
        made.direction = style.direction;
        made.flex_wrap = style.flex_wrap;
        made.align_content = style.align_content;
        made.justify = style.justify;
        made.align = style.align;
        made.gap = style.gap;
        made.column_gap = style.column_gap;
        made.row_gap = style.row_gap;
        made.grid_columns = style.grid_columns;
        made.grid_fill_columns = style.grid_fill_columns;
        return made;
    }
    // The width layouts the `width_layout` blocks among an element's children or a style's blocks declare, in source
    // order; none when there are no such blocks.
    std::optional<std::vector<WidthLayout>> width_layouts(const std::vector<Node>& nodes) {
        std::optional<std::vector<WidthLayout>> made;
        for (const auto& node : nodes) {
            if (!is_width_layout(node)) continue;
            if (!made) made.emplace();
            if (made->size() == max_width_layouts) {
                report("view_property", node.span, "Declare at most 16 width layouts.");
                continue;
            }
            if (auto layout = width_layout(node)) made->push_back(std::move(*layout));
        }
        return made;
    }
    static bool is_width_layout(const Node& node) {
        return node.shape == Node::Shape::element && node.kind == "width_layout";
    }
    // The style `style: <name>` names, which its file declares or imports, or null where there is none or check_view
    // cannot know it.
    const Style* named_style(const Property& property) {
        const auto& written = property.value;
        const bool literal =
            written.form == Written::Form::string || (written.form == Written::Form::name && !local(written.text));
        auto name = identifier(property);
        if (!name || (checking && !literal)) return nullptr;
        const auto& visible = tree.visible_styles[modules.back()];
        if (const auto found = visible.find(*name); found != visible.end()) return found->second;
        report("view_name", written.span, tree.missing_style(modules.back(), *name));
        return nullptr;
    }
    // The class `variant: <name>` gives an element of this style: `<style's class>.<name>`, for a variant block the
    // style declares. An empty string chooses none.
    std::optional<std::string> variant_class(const Property& property, const Style& style) {
        const auto& written = property.value;
        const bool literal =
            written.form == Written::Form::string || (written.form == Written::Form::name && !local(written.text));
        auto name = identifier(property);
        if (!name || name->empty() || (checking && !literal)) return std::nullopt;
        if (detail::ViewTree::has_variant(style, *name)) return tree.class_of(style) + "." + *name;
        std::string names;
        for (const auto& block : style.body.children) {
            if (!block.kind.starts_with("variant ")) continue;
            names += (names.empty() ? "`" : ", `") + block.variable + "`";
        }
        report("view_name", written.span,
               "The style " + style.name + " declares no variant '" + *name + "'" +
                   (names.empty() ? "; declare one with `variant " + *name + " { }` in it."
                                  : "; its variants are " + names + "."));
        return std::nullopt;
    }
    // One field of a timing block, `<field>: <time> [<easing>] [delay <time>]`; none when it is rejected.
    std::optional<TransitionTiming> timing(const Property& entry) {
        static constexpr std::array<std::string_view, 5> easings{"linear", "ease", "ease_in", "ease_out",
                                                                 "ease_in_out"};
        const auto before = errors.size();
        TransitionTiming made{*entry.seconds, Easing::ease, entry.delay.value_or(0)};
        if (!(made.duration >= 0))
            report("view_value", entry.value.span, "Give `" + entry.name + "` a time of at least 0s.");
        if (!(made.delay >= 0)) report("view_value", entry.span, "Give `" + entry.name + "` a delay of at least 0s.");
        if (const auto& points = entry.value.numbers; points.size() == 4) {
            made.curve = CubicBezier{points[0], points[1], points[2], points[3]};
            if (!(points[0] >= 0 && points[0] <= 1 && points[2] >= 0 && points[2] <= 1))
                report("view_value", entry.value.span, "Keep the curve's x1 and x2 within 0 to 1.");
        } else if (!entry.value.text.empty()) {
            const auto easing = std::find(easings.begin(), easings.end(), entry.value.text);
            if (easing == easings.end())
                report("view_value", entry.value.span,
                       "Ease `" + entry.name +
                           "` with linear, ease, ease_in, ease_out, ease_in_out or cubic_bezier(...), not `" +
                           entry.value.text + "`.");
            else
                made.easing = static_cast<Easing>(easing - easings.begin());
        }
        if (errors.size() != before) return std::nullopt;
        return made;
    }
    // `child_presence { enter: <timing>  exit: <timing> }`: the fades of the element's children, where a side it leaves
    // out snaps. An empty block declares none.
    std::optional<std::optional<ChildPresence>> child_presence(const Property& property) {
        const auto& entries = *property.value.members;
        if (entries.empty()) return std::optional<ChildPresence>{};
        ChildPresence made;
        bool valid = true;
        std::set<std::string, std::less<>> seen;
        for (const auto& entry : entries) {
            if (entry.name != "enter" && entry.name != "exit") {
                report("view_property", {entry.span.begin, entry.span.begin + entry.name.size()},
                       "`child_presence` times `enter` and `exit`, not `" + entry.name + "`.");
                valid = false;
            } else if (!seen.insert(entry.name).second) {
                report("view_property", entry.span, "Time `" + entry.name + "` once.");
                valid = false;
            } else if (const auto read = timing(entry)) {
                (entry.name == "enter" ? made.enter : made.exit) = {read->duration, read->easing, read->delay,
                                                                    read->curve};
            } else {
                valid = false;
            }
        }
        if (!valid) return std::nullopt;
        return std::optional<ChildPresence>{made};
    }
    // `transition { <field>: <time> [<easing>] [delay <time>] ... }`: each field it names with that field's own timing,
    // or with `all` every field with the transition's timing, which the fields it also names replace. An empty block
    // declares none, so a state block can switch its style's motion off.
    std::optional<std::optional<Transition>> transition(const Property& property) {
        using Timing = std::optional<TransitionTiming> TransitionTimings::*;
        static constexpr std::array<std::tuple<std::string_view, bool TransitionProperties::*, Timing>, 21> fields{{
            {"opacity", &TransitionProperties::opacity, &TransitionTimings::opacity},
            {"background", &TransitionProperties::background, &TransitionTimings::background},
            {"border_color", &TransitionProperties::border_color, &TransitionTimings::border_color},
            {"color", &TransitionProperties::color, &TransitionTimings::color},
            {"corner_radius", &TransitionProperties::corner_radius, &TransitionTimings::corner_radius},
            {"box_shadow", &TransitionProperties::box_shadow, &TransitionTimings::box_shadow},
            {"outline", &TransitionProperties::outline, &TransitionTimings::outline},
            {"width", &TransitionProperties::width, &TransitionTimings::width},
            {"height", &TransitionProperties::height, &TransitionTimings::height},
            {"margin", &TransitionProperties::margin, &TransitionTimings::margin},
            {"padding", &TransitionProperties::padding, &TransitionTimings::padding},
            {"gap", &TransitionProperties::gap, &TransitionTimings::gap},
            {"left", &TransitionProperties::left, &TransitionTimings::left},
            {"top", &TransitionProperties::top, &TransitionTimings::top},
            {"right", &TransitionProperties::right, &TransitionTimings::right},
            {"bottom", &TransitionProperties::bottom, &TransitionTimings::bottom},
            {"transform", &TransitionProperties::transform, &TransitionTimings::transform},
            {"layout", &TransitionProperties::layout, &TransitionTimings::layout},
            {"scroll", &TransitionProperties::scroll, &TransitionTimings::scroll},
            {"color_matrix", &TransitionProperties::color_matrix, &TransitionTimings::color_matrix},
            {"blur", &TransitionProperties::blur, &TransitionTimings::blur},
        }};
        const auto& entries = *property.value.members;
        if (entries.empty()) return std::optional<Transition>{};
        Transition made;
        bool valid = true;
        std::set<std::string, std::less<>> seen;
        for (const auto& entry : entries) {
            if (!seen.insert(entry.name).second) {
                report("view_property", entry.span, "Time `" + entry.name + "` once.");
                valid = false;
                continue;
            }
            const auto read = timing(entry);
            valid = valid && read;
            const auto timing = read.value_or(TransitionTiming{});
            if (entry.name == "all") {
                made.properties = TransitionProperties::all();
                made.duration = timing.duration;
                made.easing = timing.easing;
                made.delay = timing.delay;
                made.curve = timing.curve;
                continue;
            }
            const auto field = std::find_if(fields.begin(), fields.end(),
                                            [&](const auto& known) { return std::get<0>(known) == entry.name; });
            if (field == fields.end()) {
                report("view_property", {entry.span.begin, entry.span.begin + entry.name.size()},
                       "A transition times `all` or a field: opacity, background, border_color, color, "
                       "corner_radius, box_shadow, outline, width, height, margin, padding, gap, left, top, right, "
                       "bottom, transform, layout, scroll, color_matrix or blur, not `" +
                           entry.name + "`.");
                valid = false;
                continue;
            }
            made.properties.*std::get<1>(*field) = true;
            made.timings.*std::get<2>(*field) = timing;
        }
        if (!valid) return std::nullopt;
        return std::optional<Transition>{std::move(made)};
    }
    // The declarations a style's properties, or those of one of its state blocks, make.
    StyleDeclarations declarations(const Node& node, std::vector<ThemeBinding>& variables) {
        // A style is resolved once for the sheet, so its shader values are written out rather than read; its
        // tokens bind theme variables, which the theme resolves.
        struct Styling {
            ViewLoader& loader;
            bool earlier;
            std::vector<ThemeBinding>* outer;
            ~Styling() {
                loader.styling = earlier;
                loader.bindings = outer;
            }
        } scoped{*this, std::exchange(styling, true), std::exchange(bindings, &variables)};
        Props props;
        std::set<std::string, std::less<>> seen;
        const auto* outer = std::exchange(together, &node.properties);
        for (const auto& property : node.properties) {
            const auto& name = property.name;
            if (!seen.insert(name).second)
                report("view_property", property.span, "Set `" + name + "` once.");
            else if (property.value.form == Written::Form::token) {
                if (!token_property(property, props.style))
                    report("view_value", property.value.span,
                           "`" + name +
                               "` takes no token; tokens give colors to `background`, `color` and `border_color`, "
                               "numbers to `gap`, `corner_radius`, `grow` and `font_size`, edges to `padding`, "
                               "`margin` and `border`, sizes to `width` and `height`, a font to `font`, a "
                               "gradient to `background`, `border_color` and `mask` and a shadow to `box_shadow`.");
            } else if (name == "id" || name == "key" || name == "classes" || name == "font_role" || name == "style" ||
                       !common(property, props))
                report("view_property", property.span,
                       "A style declares how elements look, such as `padding` or `background`, not `" + name + "`." +
                           renamed(name));
        }
        together = outer;
        if (auto layouts = width_layouts(node.children)) props.style.width_layouts = std::move(*layouts);
        return std::move(props.style);
    }
    // The rule a style's properties, or one of its blocks, make for this selector, with the theme variables its
    // tokens bind.
    StyleRule rule(StyleSelector selector, const Node& node) {
        StyleRule made{std::move(selector), {}, {}, true};
        made.declarations = declarations(node, made.variables);
        return made;
    }
    // Whether a built-in kind composes a part of this name, or of this path, such as `component::field`.
    static bool known_part(std::string_view name) {
        for (const auto& widget : view_widgets())
            if (std::find(widget.parts.begin(), widget.parts.end(), name) != widget.parts.end()) return true;
        return false;
    }
    // The rules of one style's body, or of one of its part or variant blocks, for the class `subject`: its
    // properties, then each state block and each part block in source order, and then, in a style, each variant
    // block, so a variant's rules follow and replace the style's own.
    // `outer` is the path of the part whose block this is, such as `component::`, empty elsewhere.
    void style_rules(const Node& body, const std::string& subject, StyleBlock within, std::vector<StyleRule>& rules,
                     const std::string& outer = {}) {
        using Within = StyleBlock;
        rules.push_back(rule(StyleSelector::of_class(subject), body));
        std::set<std::string, std::less<>> seen;
        std::vector<const Node*> variants;
        for (const auto& block : body.children) {
            if (is_width_layout(block)) continue; // Its rule's declarations hold it.
            if (!block.variable.empty()) {
                const bool variant = block.kind.starts_with("variant ");
                if (!variant && !known_part(outer + block.variable)) {
                    std::string names;
                    for (const auto& widget : view_widgets())
                        for (const auto path : widget.parts) {
                            if (!path.starts_with(outer)) continue;
                            const auto name = "`" + std::string(path.substr(outer.size())) + "`";
                            if (name.find("::") == std::string::npos && names.find(name) == std::string::npos)
                                names += (names.empty() ? "" : ", ") + name;
                        }
                    const auto inside = outer.empty() ? "" : " in `" + outer.substr(0, outer.size() - 2) + "`";
                    report("view_property", block.span,
                           "No element composes a part named '" + block.variable + "'" + inside +
                               (names.empty() ? ", which holds no parts." : "; parts are " + names + "."));
                } else if (!seen.insert(block.kind).second) {
                    report("view_property", block.span, "Write one `" + block.kind + "` block in a style.");
                } else if (variant) {
                    variants.push_back(&block);
                } else {
                    style_rules(block, subject + "::" + block.variable, Within::part, rules,
                                outer + block.variable + "::");
                }
                continue;
            }
            StyleStates states;
            if (block.kind == "hover")
                states.hover = true;
            else if (block.kind == "active")
                states.active = true;
            else if (block.kind == "focus")
                states.focus = true;
            else if (block.kind == "disabled")
                states.disabled = true;
            else if (block.kind == "selected")
                states.selected = true;
            else {
                report("view_property", block.span,
                       std::string(within == Within::part      ? "A part's"
                                   : within == Within::variant ? "A variant's"
                                                               : "A style's") +
                           " blocks are `hover`, `active`, `focus`, `disabled` and `selected`" +
                           (within == Within::part      ? ""
                            : within == Within::variant ? " and parts"
                                                        : ", parts and variants") +
                           ", not `" + block.kind + "`.");
                continue;
            }
            if (!seen.insert(block.kind).second) {
                report("view_property", block.span, "Write one `" + block.kind + "` block in a style.");
                continue;
            }
            rules.push_back(rule(StyleSelector::of_class(subject, states), block));
        }
        for (const auto* variant : variants)
            style_rules(*variant, subject + "." + variant->variable, Within::variant, rules);
    }
    // The rules of every style the view's files declare, in the order the files were loaded and each file's source
    // order.
    std::vector<StyleRule> styles() {
        tokens();
        const auto outer = modules;
        std::vector<StyleRule> rules;
        for (const auto& style : tree.styles) {
            modules = {style.module};
            style_rules(style.body, tree.class_of(style), StyleBlock::style, rules);
        }
        modules = outer;
        return rules;
    }

    // Does `work` with the item of this `for` that a record is, whose fields it reaches by the loop's variable.
    template<class Work>
    void with_record(const Node& loop, const ViewRecord& record, const RecordDeclaration* declared, const Work& work) {
        const auto outer = locals.size();
        locals.push_back({.name = loop.variable, .value = std::nullopt, .record = declared});
        for (const auto& [field, value] : record)
            if (!declared || std::any_of(declared->fields.begin(), declared->fields.end(),
                                         [&](const auto& f) { return f.name == field; }))
                locals.push_back({loop.variable + "." + field, value});
        work();
        locals.resize(outer);
    }

    // Hands `compose` the nodes an `if` or `for` stands for, in order: those of the chosen arm, or the body once for each
    // item. Returns whether the node is one of them.
    template<class Compose> bool chosen(const Node& node, const Compose& compose) {
        if (node.shape == Node::Shape::branch) {
            for (std::size_t i = 0; i < node.arms.size(); ++i) {
                if (node.conditions[i]) {
                    const auto condition = evaluate(*node.conditions[i]);
                    if (!condition && !checking) break;
                    const auto* flag = condition ? std::get_if<bool>(&*condition) : nullptr;
                    if (condition && !flag) {
                        report("view_value", node.conditions[i]->span,
                               "Give `if` a bool condition, not " + type_of(*condition) + ".");
                        if (!checking) break;
                    }
                    if (!checking && !*flag) continue;
                }
                compose(node.arms[i]);
                if (!checking) break; // Checking composes every arm.
            }
            return true;
        }
        if (node.shape != Node::Shape::loop) return false;
        const auto items = list(node);
        if (!items || !distinct(*items, node)) return true;
        const auto* records = records_of(*items);
        const auto* declared = records ? typed_records(node.collection) : nullptr;
        if (declared && !conforms(*records, *declared, node)) return true;
        repetitions.push_back({&node, depth, records != nullptr, {}});
        if (records)
            for (const auto& record : *records) with_record(node, record, declared, [&] { compose(node.children); });
        else
            for (const auto& item : *strings_of(*items)) {
                locals.push_back({node.variable, Scalar(item)});
                compose(node.children);
                locals.pop_back();
            }
        repetitions.pop_back();
        return true;
    }

    // Composes these nodes in order: elements, the chosen arm of each `if`, each item of each `for`, and the
    // invocation's content where a Slot stands.
    void children(const std::vector<Node>& nodes, std::vector<Element>& out) {
        const bool direct = &nodes == element_children;
        for (const auto& node : nodes) {
            if (expanded > max_document_nodes) return;
            if (is_width_layout(node)) {
                // The element's own blocks are its width layouts; one under `if` or `for` belongs to no element.
                if (!direct)
                    report("view_property", node.span,
                           "Write `width_layout` directly in an element or a style, not under `if` or `for`.");
                continue;
            }
            if (chosen(node, [&](const std::vector<Node>& nodes) { children(nodes, out); })) continue;
            if (node.shape == Node::Shape::fill) {
                fill(node);
            } else if (node.kind == "Slot") {
                if (slots.empty()) {
                    report("view_kind", node.span, "Write a Slot inside a component.");
                    continue;
                }
                if (const auto* declared = passing(node)) {
                    place(node, *declared, out);
                    continue;
                }
                std::optional<std::string> name;
                for (const auto& property : node.properties)
                    if (property.event || property.name != "name" || name)
                        report("view_property", property.span,
                               "A Slot takes only one `name`, and the props its component declares with "
                               "`slot <name>(<prop>: <type>)`.");
                    else if (property.value.form != Written::Form::name || local(property.value.text))
                        report("view_value", property.value.span, "Name the slot with a bare name: `name: header`.");
                    else
                        name = property.value.text;
                if (!node.children.empty())
                    report("view_property", node.children.front().span, "A Slot holds no child elements.");
                auto& slotted = slots.back();
                if (!name) {
                    slotted.placed = true;
                    for (const auto& element : *slotted.content) out.push_back(element);
                } else if (const auto found = slotted.named->find(*name); found != slotted.named->end()) {
                    // A named slot the invocation does not fill places nothing.
                    found->second.placed = true;
                    for (const auto& element : found->second.content) out.push_back(element);
                }
            } else {
                const auto pending = lists.size();
                if (auto composed = element(node)) out.push_back(std::move(*composed));
                // A ComboBox's list or a ColorPicker's panel is a Portal layer composed right after its field.
                if (in_toolbar) continue;
                for (auto at = pending; at < lists.size(); ++at) out.push_back(std::move(lists[at]));
                lists.erase(lists.begin() + static_cast<std::ptrdiff_t>(pending), lists.end());
            }
        }
    }
    // `slot <name> { ... }` written in an invocation, directly or in its `if` and `for`: composes what fills the
    // named slot its component declares.
    void fill(const Node& node) {
        if (!filling || filling->depth != depth) {
            report("view_kind", node.span, "Write `slot " + node.variable + " { }` inside a component's invocation.");
            return;
        }
        auto& invocation = *filling;
        if (!invocation.declared.contains(node.variable)) {
            report("view_property", node.span,
                   invocation.component->name + " has no slot `" + node.variable +
                       "`; its body names one with `Slot { "
                       "name: " +
                       node.variable + " }`.");
            return;
        }
        const auto [found, added] = invocation.fills.try_emplace(node.variable);
        if (!added && !checking) {
            report("view_property", node.span, "Fill slot `" + node.variable + "` once.");
            return;
        }
        found->second.span = node.span;
        const auto* declared = invocation.component->slot(node.variable);
        for (const auto& [name, span] : node.taken)
            if (!declared || std::none_of(declared->props.begin(), declared->props.end(),
                                          [&](const Prop& prop) { return prop.name == name; }))
                report("view_property", span,
                       invocation.component->name + " passes no `" + name + "` to slot `" + node.variable + "`.");
        if (declared) {
            found->second.passed.emplace_back(&node, locals);
            return;
        }
        // What fills a slot is the caller's content; a `slot` inside it fills nothing of this invocation.
        const auto outer = std::exchange(filling, nullptr);
        children(node.children, found->second.content);
        filling = outer;
    }
    // The declaration of the props a Slot passes, or null where it passes none.
    const SlotDeclaration* passing(const Node& node) const {
        for (const auto& property : node.properties)
            if (!property.event && property.name == "name" && property.value.form == Written::Form::name)
                return active.back()->slot(property.value.text);
        return nullptr;
    }
    // Composes what fills a slot that passes props where its Slot stands, once for each time it is composed. The
    // content reads its caller's names and the props it takes; its IDs belong to the component's instance and the
    // Slot's `key`, so repeated content keeps its instances apart.
    void place(const Node& node, const SlotDeclaration& declared, std::vector<Element>& out) {
        keyed(node);
        const auto key = std::exchange(accepted_key, std::nullopt);
        std::vector<Local> given;
        bool valid = true;
        std::set<std::string, std::less<>> seen;
        for (const auto& property : node.properties) {
            const auto name = (property.event ? "on " : "") + property.name;
            if (!seen.insert(name).second) {
                report("view_property", property.span, "Set `" + name + "` once.");
                valid = false;
                continue;
            }
            if (name == "name" || name == "key") continue;
            const auto prop = std::find_if(declared.props.begin(), declared.props.end(),
                                           [&](const Prop& prop) { return prop.name == property.name; });
            if (prop == declared.props.end()) {
                report("view_property", property.span,
                       "Slot `" + declared.name + "` declares no prop `" + property.name + "`.");
                valid = false;
            } else if (auto local = passed(property, *prop, modules.back()))
                given.push_back(std::move(*local));
            else
                valid = false;
        }
        for (const auto& prop : declared.props)
            if (const auto name = (prop.type == Prop::Type::command ? "on " : "") + prop.name; !seen.contains(name)) {
                report("view_property", node.span, "Slot `" + declared.name + "` needs `" + name + "`.");
                valid = false;
            }
        if (!node.children.empty())
            report("view_property", node.children.front().span, "A Slot holds no child elements.");
        const auto found = slots.back().named->find(declared.name);
        if (!valid || found == slots.back().named->end()) return;
        // The caller's context is the component's without the component's own entries.
        const auto slotted = std::move(slots.back());
        const auto* component = active.back();
        const auto module = modules.back();
        slots.pop_back();
        active.pop_back();
        modules.pop_back();
        const auto outer_repetitions = std::exchange(repetitions, {});
        auto* const outer_filling = std::exchange(filling, nullptr);
        if (key) owners.push_back(*key);
        ++placing;
        for (const auto& [content, names] : found->second.passed) {
            auto reached = names;
            for (const auto& [name, span] : content->taken) {
                const auto local =
                    std::find_if(given.begin(), given.end(), [&](const Local& local) { return local.name == name; });
                if (local != given.end()) reached.push_back(*local);
            }
            auto outer = std::exchange(locals, std::move(reached));
            children(content->children, out);
            locals = std::move(outer);
        }
        --placing;
        if (key) owners.pop_back();
        filling = outer_filling;
        repetitions = outer_repetitions;
        modules.push_back(module);
        active.push_back(component);
        slots.push_back(slotted);
    }

    // The record a list holds that the interface, or the prop that passes it on, declares as `list<Record>`.
    const RecordDeclaration* typed_records(std::string_view name) const {
        if (const auto* entry = local_entry(name)) return entry->passes ? entry->record : nullptr;
        if (local(name)) return nullptr;
        for (const auto& requirement : tree.interface)
            if (requirement.kind == Requirement::Kind::input && requirement.name == name && !requirement.record.empty())
                return tree.record(requirement.record);
        return nullptr;
    }
    // Whether a field's value is of a record field's type, optional or not.
    static bool of_type(const ViewField& value, const TypeName& type) {
        using K = TypeName::Kind;
        const auto kind = type.kind == K::optional ? type.item.front().kind : type.kind;
        return (kind == K::string && std::holds_alternative<std::string>(value)) ||
               (kind == K::number && std::holds_alternative<double>(value)) ||
               (kind == K::boolean && std::holds_alternative<bool>(value));
    }
    // Whether every record of a typed list has each field its record declares, unless optional, of its type; reports
    // the first that does not at the `for`'s list.
    bool conforms(const std::vector<ViewRecord>& records, const RecordDeclaration& declared, const Node& node) {
        for (std::size_t i = 0; i < records.size(); ++i)
            for (const auto& field : declared.fields) {
                const auto found = records[i].find(field.name);
                const auto which = "Record " + std::to_string(i) + " of '" + node.collection + "'";
                if (found == records[i].end()) {
                    if (field.type.kind == TypeName::Kind::optional) continue;
                    report("view_value", node.collection_span,
                           which + " has no field '" + field.name + "', which " + declared.name + " requires.");
                    return false;
                }
                if (!of_type(found->second, field.type)) {
                    report("view_value", node.collection_span,
                           which + " has '" + field.name + "' as " + type_of(found->second) + "; " + declared.name +
                               " declares it " + field.type.text() + ".");
                    return false;
                }
            }
        return true;
    }

    // The records of a list a property names, such as a Table's rows.
    std::optional<std::shared_ptr<const std::vector<ViewRecord>>> records(const Property& property) {
        const auto& written = property.value;
        if (written.form != Written::Form::name) {
            report("view_value", written.span, "Name a list of records for `" + property.name + "`.");
            return std::nullopt;
        }
        const auto& name = written.text;
        const auto reached = passed_on(name, Reach::list);
        if (!reached) {
            report("view_value", written.span,
                   "'" + name + "' is a prop or an item that passes on no list of records; `" + property.name +
                       "` reads one.");
            return std::nullopt;
        }
        if (!reaches(*reached, written.span, Reach::list)) return std::nullopt;
        const auto& names = scope(*reached);
        const auto found = names.lists_.find(*reached);
        const auto* list =
            found == names.lists_.end() ? nullptr : std::get_if<Value<std::vector<ViewRecord>>>(&found->second);
        if (!list) {
            report("view_name", written.span,
                   found != names.lists_.end() || names.contains(*reached)
                       ? "'" + name + "' is neither a list of records nor host data; `" + property.name +
                             "` reads one of them."
                       : "No list or host data the view reaches is named '" + name + "'.");
            return std::nullopt;
        }
        try {
            return list->share();
        } catch (const ReactiveError& error) {
            errors.push_back(error.diagnostic());
            return std::nullopt;
        }
    }
    // The list of strings a property names, such as a TreeView's selected keys.
    std::optional<std::vector<std::string>> names(const Property& property) {
        const auto& written = property.value;
        const auto passed = written.form == Written::Form::name ? passed_on(written.text, Reach::list) : std::nullopt;
        if (!passed) {
            report("view_value", written.span, "Name a list of strings for `" + property.name + "`.");
            return std::nullopt;
        }
        const auto& name = written.text;
        if (!reaches(*passed, written.span, Reach::list)) return std::nullopt;
        const auto& reached = scope(*passed);
        const auto found = reached.lists_.find(*passed);
        const auto* list =
            found == reached.lists_.end() ? nullptr : std::get_if<Value<std::vector<std::string>>>(&found->second);
        if (!list) {
            report("view_name", written.span,
                   reached.contains(*passed)
                       ? "'" + name + "' is not a list of strings; `" + property.name + "` reads one."
                       : "No list the view reaches is named '" + name + "'.");
            return std::nullopt;
        }
        try {
            return list->read();
        } catch (const ReactiveError& error) {
            errors.push_back(error.diagnostic());
            return std::nullopt;
        }
    }
    // A record field as a cell or key shows it: a string as written, a number in its shortest decimal form.
    static std::string shown(const ViewField& field) {
        if (const auto* text = std::get_if<std::string>(&field)) return *text;
        if (const auto* number = std::get_if<double>(&field)) return format_number(*number);
        return std::get<bool>(field) ? "true" : "false";
    }
    // The items a `for` repeats over, shared with the value that holds them: strings, which distinct() checks, or
    // records whose elements' keys tell them apart.
    using Items =
        std::variant<std::shared_ptr<const std::vector<std::string>>, std::shared_ptr<const std::vector<ViewRecord>>>;
    static const std::vector<std::string>* strings_of(const Items& items) {
        const auto* found = std::get_if<0>(&items);
        return found ? found->get() : nullptr;
    }
    static const std::vector<ViewRecord>* records_of(const Items& items) {
        const auto* found = std::get_if<1>(&items);
        return found ? found->get() : nullptr;
    }
    std::optional<Items> list(const Node& node) {
        const auto name = passed_on(node.collection, Reach::list);
        if (name && !reaches(*name, node.collection_span, Reach::list)) return std::nullopt;
        const auto& names = scope(name.value_or(node.collection));
        const auto found = name ? names.lists_.find(*name) : names.lists_.end();
        if (found == names.lists_.end()) {
            report("view_name", node.collection_span,
                   !name || names.contains(*name) ? "'" + node.collection + "' is not a list; `for` repeats over one."
                                                  : "No list the view reaches is named '" + node.collection + "'.");
            return std::nullopt;
        }
        Items items;
        try {
            std::visit([&](const auto& list) { items = list.share(); }, found->second);
        } catch (const ReactiveError& error) {
            errors.push_back(error.diagnostic());
            return std::nullopt;
        }
        return items;
    }
    // Whether no string of a `for`'s list repeats; reports the first that does.
    bool distinct(const Items& items, const Node& node) {
        const auto* strings = strings_of(items);
        if (!strings) return true;
        std::unordered_set<std::string_view> seen;
        for (const auto& item : *strings)
            if (!seen.insert(item).second) {
                report("view_value", node.collection_span,
                       "Repeat over distinct items: '" + item + "' appears in '" + node.collection + "' twice.");
                return false;
            }
        return true;
    }
    // Checks an element's `key`. An element a `for` repeats may take one, a string or a number distinct among the
    // elements that `for` repeats, and needs one when the `for` repeats over records; no other element takes one.
    void keyed(const Node& node) {
        accepted_key.reset();
        const auto found = std::find_if(node.properties.begin(), node.properties.end(), [](const Property& property) {
            return !property.event && property.name == "key";
        });
        auto* repetition = !repetitions.empty() && repetitions.back().depth == depth ? &repetitions.back() : nullptr;
        const auto loop = [&] {
            return "`for " + repetition->loop->variable + " in " + repetition->loop->collection + "`";
        };
        if (found == node.properties.end()) {
            if (repetition && repetition->records)
                report("view_property", node.span,
                       node.kind + " needs `key`: " + loop() + " repeats over records, which keys tell apart.");
            return;
        }
        if (!repetition) {
            report("view_property", found->span, "Only an element a `for` repeats takes `key`.");
            return;
        }
        const auto key = scalar(*found);
        if (!key) return;
        if (std::holds_alternative<bool>(*key)) {
            report("view_value", found->value.span, "Give `key` a string or a number, not a bool.");
            return;
        }
        // Every arm composes when checking, so arms that each key an element alike are not repeats.
        if (!checking && std::find(repetition->keys.begin(), repetition->keys.end(), *key) != repetition->keys.end()) {
            const auto* text = std::get_if<std::string>(&*key);
            report("view_value", found->value.span,
                   "Give each element " + loop() + " repeats its own key" +
                       (text ? "; '" + *text + "' repeats." : "; this one repeats."));
            return;
        }
        repetition->keys.push_back(*key);
        if (const auto* text = std::get_if<std::string>(&*key))
            accepted_key = *text;
        else
            accepted_key = format_number(std::get<double>(*key));
    }

    // Makes the states the component declares, or finds this instance's, as local names bound like binding props.
    bool local_states(const Node& node, const Component& component, const std::optional<std::string>& owner) {
        if (component.states.empty()) return true;
        if (!owner) {
            report("view_state", node.span,
                   component.name + " keeps state of its own; give each instance an `id`, or a `key` where a `for` "
                                    "repeats it.");
            return false;
        }
        if (!instances) {
            report("view_state", node.span,
                   component.name + " keeps state of its own, which a runtime holds: mount the view, or compose it "
                                    "with the Scope of a C++ composition.");
            return false;
        }
        const auto path = qualified(*owner);
        auto& store = *instances->states_;
        // Every arm composes when checking, so two may write one instance.
        if (!store.claim(path) && !checking) {
            report("view_state", node.span,
                   "Two instances with states are '" + path + "'; give each its own `id` or `key`.");
            return false;
        }
        const auto kind = file() + "#" + component.name;
        ViewMemo::Instance used{path, hiding, {}};
        bool valid = true;
        for (const auto& declared : component.states) {
            using T = LocalState::Type;
            const char* const types[] = {"a bool", "an int", "a float", "a string", "a string", "a double"};
            const auto value = scalar(Property{declared.name, false, declared.initial, declared.span});
            if (!value) {
                valid = false;
                continue;
            }
            const auto* number = std::get_if<double>(&*value);
            const bool fits = declared.type == T::boolean ? std::holds_alternative<bool>(*value)
                              : declared.type == T::integer
                                  ? number && *number == std::trunc(*number) && std::abs(*number) <= 2147483647.0
                              : declared.type == T::decimal || declared.type == T::real
                                  ? number != nullptr
                                  : std::holds_alternative<std::string>(*value);
            if (!fits) {
                report("view_value", declared.initial.span,
                       "Give state `" + declared.name + "` " + types[static_cast<int>(declared.type)] + ".");
                valid = false;
                continue;
            }
            const auto name = own_name(path, declared.name);
            const auto keep = [&]<class S>(std::type_identity<S>, auto initial) {
                own().state(name, store.state<S>(path, kind, declared.name, std::function<S()>(initial), hiding));
            };
            const auto failed = store.errors_.size();
            try {
                switch (declared.type) {
                    case T::boolean:
                        keep(std::type_identity<bool>{}, [&] { return std::get<bool>(*value); });
                        break;
                    case T::integer:
                        keep(std::type_identity<int>{}, [&] { return static_cast<int>(*number); });
                        break;
                    case T::decimal:
                        keep(std::type_identity<float>{}, [&] { return static_cast<float>(*number); });
                        break;
                    case T::real:
                        keep(std::type_identity<double>{}, [&] {
                            return declared.initial.form == Written::Form::numbers ? declared.initial.exact : *number;
                        });
                        break;
                    case T::string:
                        keep(std::type_identity<std::string>{}, [&] { return std::get<std::string>(*value); });
                        break;
                    case T::text_edit:
                        keep(std::type_identity<TextEditState>{}, [&] {
                            auto made = store.text_(std::get<std::string>(*value), TextLines::single);
                            if (made) return std::move(*made.value);
                            report("view_value", declared.initial.span, made.diagnostics.front().message);
                            return *store.text_("", TextLines::single).value;
                        });
                        break;
                }
            } catch (const ReactiveError& error) {
                report("view_state", declared.span, error.diagnostic().message);
                valid = false;
                continue;
            }
            valid = valid && store.errors_.size() == failed;
            used.states.emplace_back(declared.name, store.serial(path, declared.name));
            locals.push_back({declared.name, Scalar(name), false, true});
        }
        if (memo) memo->instances.push_back(std::move(used));
        return valid;
    }

    static bool matches(const Scalar& value, Prop::Type type) {
        return value.index() == (type == Prop::Type::string ? 0u : type == Prop::Type::number ? 1u : 2u);
    }
    static const char* type_name(Prop::Type type) {
        return type == Prop::Type::string ? "a string" : type == Prop::Type::number ? "a number" : "a bool";
    }
    // What a property gives a component's prop or a slot prop, as the local name that reads it, or nothing where it
    // does not fit and is reported. `module` is the file that declares the prop.
    std::optional<Local> passed(const Property& property, const Prop& declared, std::size_t module) {
        const bool commanded = declared.type == Prop::Type::command;
        if (property.event != commanded) {
            report("view_property", property.span,
                   commanded
                       ? "Give command prop `" + property.name + "` as `on " + property.name + ": <command>`."
                       : "`" + property.name + "` is not a command prop; give it as `" + property.name + ": <value>`.");
            return std::nullopt;
        }
        if (commanded) {
            std::string name;
            const auto handle = command(property, &name);
            if (!handle) return std::nullopt;
            return Local{property.name, Scalar(std::move(name)), true, false, handle->arguments()};
        }
        if (declared.type == Prop::Type::binding) {
            // The prop holds the state's name in the scope, so what receives it binds the state itself.
            const bool vowel = std::string_view("aeiou").find(declared.state.front()) != std::string_view::npos;
            std::string name;
            if (!state(property, declared.states, (vowel ? "an " : "a ") + declared.state + " state", &name))
                return std::nullopt;
            return Local{property.name, Scalar(std::move(name)), false, true};
        }
        using P = Prop::Type;
        if (declared.type == P::data || declared.type == P::strings || declared.type == P::records ||
            declared.type == P::element)
            return passing_on(property, declared, module);
        auto value = scalar(property);
        if (!value) return std::nullopt;
        if (!matches(*value, declared.type)) {
            report("view_value", property.value.span,
                   "Give `" + property.name + "` " + type_name(declared.type) + ", not " + type_of(*value) + ".");
            return std::nullopt;
        }
        return Local{property.name, std::move(*value)};
    }

    // The local name of a prop that passes on host data, a list or a host element: what the property names, by its name
    // in the scope, so a prop that passes on another prop's reaches the same.
    std::optional<Local> passing_on(const Property& property, const Prop& declared, std::size_t module) {
        const auto& written = property.value;
        const auto reach = reach_of(declared.type);
        const std::string noun = noun_of(declared.type);
        const auto name = written.form == Written::Form::name ? passed_on(written.text, reach) : std::nullopt;
        if (!name) {
            report("view_value", written.span,
                   written.form == Written::Form::name
                       ? "'" + written.text + "' is a prop or an item that does not pass on " + noun + "; `" +
                             property.name + "` takes one."
                       : "Give `" + property.name + "` the name of " + noun + ".");
            return std::nullopt;
        }
        if (!reaches(*name, written.span, reach)) return std::nullopt;
        const auto& names = scope(*name);
        const auto list = names.lists_.find(*name);
        const bool fits = declared.type == Prop::Type::data ? names.data_.contains(*name)
                          : declared.type == Prop::Type::element
                              ? names.elements_.contains(*name)
                              : list != names.lists_.end() &&
                                    (declared.type == Prop::Type::strings) ==
                                        std::holds_alternative<Value<std::vector<std::string>>>(list->second);
        if (!fits) {
            report("view_name", written.span,
                   names.contains(*name)
                       ? "'" + written.text + "' is not " + noun + "; `" + property.name + "` takes that."
                       : "Nothing the view reaches is named '" + written.text + "'; `" + property.name + "` takes " +
                             noun + ".");
            return std::nullopt;
        }
        const RecordDeclaration* record = nullptr;
        if (!declared.record.empty()) {
            record = tree.visible_records[module].find(declared.record)->second;
            const auto* given = typed_records(written.text);
            if (given && given != record) {
                report("view_name", written.span,
                       "'" + written.text + "' is a list of " + given->name + "; `" + property.name +
                           "` takes a list of " + record->name + ".");
                return std::nullopt;
            }
        }
        return Local{.name = property.name, .value = Scalar(*name), .record = record, .passes = declared.type};
    }

    // The component an element of this kind invokes, in the file being composed, or null.
    const Component* component_of(const Node& node) const {
        const auto& visible = tree.visible[modules.back()];
        const auto found = visible.find(node.kind);
        return found == visible.end() ? nullptr : found->second;
    }
    // The kind of the entries a component stands for, such as a Tab, directly or as another component does, or null
    // where it stands for an element.
    const std::string* entries_of(const Component& component) const {
        const auto* at = &component;
        for (std::size_t steps = 0; steps <= tree.components.size(); ++steps) {
            // A component the file calls by an entry's name is what the name means there.
            const auto& visible = tree.visible[at->module];
            const auto found = visible.find(at->root.kind);
            if (found == visible.end()) return entry_kind(at->root.kind) ? &at->root.kind : nullptr;
            at = found->second;
        }
        return nullptr; // Components that use each other.
    }
    // Where an entry of this kind stands.
    static std::string place_of(std::string_view kind) {
        return kind == "Option"        ? "inside a Dropdown, ComboBox or RadioGroup"
               : kind == "Tab"         ? "inside Tabs"
               : kind == "Component"   ? "inside a VectorInput"
               : kind == "Section"     ? "inside an Accordion"
               : kind == "TableColumn" ? "inside a Table or TreeTable"
               : kind == "MenuBarMenu" ? "inside a MenuBar"
               : kind == "MenuSeparator"
                   ? "between the MenuItems of a menu"
                   : "inside a MenuBarMenu, a Menu, a ContextMenu or another MenuItem of a MenuBar";
    }
    static std::string with_article(std::string_view kind) {
        return (kind == "Option" ? "an " : "a ") + std::string(kind);
    }

    // A component invocation that stands for an element. `inherited` is the ID it takes, without one of its own, as
    // the root of another component.
    std::optional<Element> invoke(const Node& node, const Component& component,
                                  const std::optional<std::string>& inherited) {
        std::optional<Element> made;
        invocation(node, component, [&](const std::optional<std::string>& own) {
            if (!component.more.empty()) {
                report("view_syntax", component.more.front().span,
                       "Close the component with `}` after its one element; '" + component.root.kind +
                           "' is a component here, not an entry.");
                return;
            }
            const bool root_named =
                std::any_of(component.root.properties.begin(), component.root.properties.end(),
                            [](const Property& property) { return !property.event && property.name == "id"; });
            // The root takes the ID as if it wrote it, so a ComboBox names its parts by it.
            if (!root_named) root_id = own ? own : inherited;
            made = element(component.root);
            if (made && inherited && !own && root_named) made = made->id(*inherited);
        });
        return made;
    }

    // A component invocation: its props evaluated where it stands, its children composed there for its Slot, and its
    // body composed by `compose` with only its props as local names, unless a problem was found before. `compose` is
    // given the ID the invocation writes, qualified, if any.
    template<class Compose> void invocation(const Node& node, const Component& component, const Compose& compose) {
        if (std::find(active.begin(), active.end(), &component) != active.end()) {
            report("view_kind", node.span, "Component '" + component.name + "' uses itself.");
            return;
        }
        std::vector<Local> props;
        bool valid = true;
        // The invocation's ID, or else the key its `for` accepted.
        std::optional<std::string> owner = std::exchange(accepted_key, std::nullopt);
        bool named = false; // Whether the owner is the invocation's ID.
        std::set<std::string, std::less<>> seen;
        for (const auto& property : node.properties) {
            const auto key = (property.event ? "on " : "") + property.name;
            if (!seen.insert(key).second) {
                report("view_property", property.span, "Set `" + key + "` once.");
                valid = false;
                continue;
            }
            if (key == "key") continue; // The `for` that repeats the invocation checks it.
            if (key == "id") {
                // The invocation's ID names the component's root and qualifies the IDs its body writes.
                if (auto value = identifier(property)) {
                    if (value->empty())
                        report("view_value", property.value.span, "Give `id` a name that is not empty.");
                    owner = std::move(*value);
                    named = true;
                } else
                    valid = false;
                continue;
            }
            const auto declared = std::find_if(component.props.begin(), component.props.end(),
                                               [&](const Prop& prop) { return prop.name == property.name; });
            if (declared == component.props.end()) {
                report("view_property", property.span, component.name + " has no prop `" + property.name + "`.");
                valid = false;
                continue;
            }
            if (auto given = passed(property, *declared, component.module))
                props.push_back(std::move(*given));
            else
                valid = false;
        }
        for (const auto& prop : component.props) {
            const auto key = (prop.type == Prop::Type::command ? "on " : "") + prop.name;
            if (seen.contains(key)) continue;
            if (!prop.fallback) {
                report("view_property", node.span, component.name + " needs `" + key + "`.");
                valid = false;
                continue;
            }
            // A default reads no prop or item and is located in the component's file.
            auto outer = std::exchange(locals, {});
            modules.push_back(component.module);
            auto value = scalar(Property{prop.name, false, *prop.fallback, prop.span});
            if (value && !matches(*value, prop.type)) {
                report("view_value", prop.fallback->span,
                       "Give `" + prop.name + "` " + type_name(prop.type) + ", not " + type_of(*value) + ".");
                value.reset();
            }
            modules.pop_back();
            locals = std::move(outer);
            if (!value) {
                valid = false;
                continue;
            }
            props.push_back({prop.name, std::move(*value)});
        }
        std::vector<Element> content;
        Filling filled{&component, depth, {}, {}};
        placed_slots(component, filled.declared);
        const auto caller = std::exchange(filling, &filled);
        children(node.children, content);
        filling = caller;
        if (!valid) return;
        auto outer = std::exchange(locals, std::move(props));
        slots.push_back({&content, &filled.fills});
        active.push_back(&component);
        modules.push_back(component.module);
        const bool stated = local_states(node, component, owner);
        const auto own = named ? std::optional(qualified(*owner)) : std::nullopt;
        if (owner) owners.push_back(*owner);
        if (stated) compose(own);
        if (owner) owners.pop_back();
        modules.pop_back();
        active.pop_back();
        const bool placed = slots.back().placed;
        slots.pop_back();
        locals = std::move(outer);
        if (!stated) return;
        if (!content.empty() && !placed) {
            const auto first = std::find_if(node.children.begin(), node.children.end(),
                                            [](const Node& child) { return child.shape != Node::Shape::fill; });
            report("view_property", first->span, component.name + " has no Slot for the elements written inside it.");
        }
        for (const auto& [name, fill] : filled.fills)
            if (!fill.content.empty() && !fill.placed)
                report("view_property", fill.span, component.name + " places no Slot named `" + name + "` here.");
    }

    // Calls `work` with each entry of this kind among a widget's children, through `if`, `for` and the components that
    // stand for such entries, whose files and props the entry is read with. Returns whether that found a problem in
    // none of them itself.
    template<class Work>
    bool each_entry(const Node& widget, std::span<const Node> nodes, std::string_view kind, const Work& work) {
        bool settled = true;
        for (const auto& node : nodes) {
            if (expanded > max_document_nodes) return false;
            const auto before = errors.size();
            if (chosen(node, [&](const std::vector<Node>& within) {
                    settled = each_entry(widget, within, kind, work) && settled;
                })) {
                settled = settled && errors.size() == before;
                continue;
            }
            const auto fits = [&](std::string_view found) {
                return found == kind || (kind == "MenuItem" && found == "MenuSeparator");
            };
            const auto* component =
                node.shape == Node::Shape::element && !fits(node.kind) ? component_of(node) : nullptr;
            const auto* stands = component ? entries_of(*component) : nullptr;
            if (node.shape != Node::Shape::element || !(fits(node.kind) || (stands && fits(*stands)))) {
                report("view_kind", node.span,
                       widget.kind + " holds only " + std::string(kind) + " elements, not '" + node.kind + "'" +
                           (stands ? ", which stands for " + with_article(*stands) : std::string()) + ".");
                settled = false;
            } else if (++expanded > max_document_nodes) {
                report("view_size", node.span,
                       "Keep the composed view within " + std::to_string(max_document_nodes) + " elements.");
                settled = false;
            } else if (component) {
                // Its entries have keys of their own, so a `key` only names the invocation, as an `id` does.
                accepted_key.reset();
                if (std::ranges::any_of(node.properties, [](const Property& property) {
                        return !property.event && property.name == "key";
                    }))
                    keyed(node);
                ++depth; // A `for` around the invocation repeats it, not what it holds.
                invocation(node, *component, [&](const std::optional<std::string>&) {
                    settled = each_entry(widget, std::span(&component->root, 1), kind, work) && settled;
                    settled = each_entry(widget, component->more, kind, work) && settled;
                });
                --depth;
                settled = settled && errors.size() == before;
            } else {
                work(node);
            }
        }
        return settled;
    }

    // An Option of a Dropdown, ComboBox or RadioGroup, a Tab of Tabs or a Section of an Accordion, whose children
    // are its panel, with the properties its descriptors list.
    struct Entry {
        std::string key, label;
        std::vector<Element> panel;
        const ViewScope::State* expanded = nullptr;
        GridTrack width = GridTrack::fraction();
        bool wrap = true;
        float min_width = TableColumn{}.min_width;
        bool disabled = false;
        std::optional<CommandHandle> activate; // A menu's or a menu item's command.
        SourceSpan activated;                  // Where it is named.
        std::string icon, shortcut;
        std::optional<bool> checked;
        bool radio = false;
        bool separator = false;            // A MenuSeparator, which has none of the others.
        std::vector<Entry> items;          // The items of a MenuBarMenu or of a MenuItem's submenu.
        std::optional<SourceSpan> submenu; // The first thing a MenuItem holds.
        std::size_t module = 0;            // The file that writes it.
    };
    // Marks the Slots written in content that is not composed as placed: they take what the invocation passes them
    // once the content shows.
    void place_slots(const std::vector<Node>& nodes) {
        for (const auto& node : nodes) {
            if (node.shape == Node::Shape::element && node.kind == "Slot") {
                std::set<std::string, std::less<>> names;
                placed_slots(node, names);
                if (names.empty()) slots.back().placed = true;
                for (const auto& name : names)
                    if (const auto found = slots.back().named->find(name); found != slots.back().named->end())
                        found->second.placed = true;
            }
            place_slots(node.children);
            for (const auto& arm : node.arms) place_slots(arm);
        }
    }
    void hold(const std::string& content) {
        if (instances) instances->states_->hold(content);
        if (memo) memo->hidden.push_back(content);
    }
    // What names the Tabs or Accordion across compositions and reloads: its qualified ID.
    std::string container_of(const Node& node) {
        const auto id = std::find_if(node.properties.begin(), node.properties.end(),
                                     [](const Property& property) { return !property.event && property.name == "id"; });
        if (id == node.properties.end()) return qualified(node.kind);
        const auto reported = errors.size();
        auto name = identifier(*id);
        errors.resize(reported); // The element's own `id` reports it.
        return qualified(name.value_or(node.kind));
    }
    // `selected` is the key Tabs show, for a Tab, `container` the element that holds it, and `label_error` the code an
    // empty label has there.
    std::optional<Entry> entry(const Node& node, std::span<const ViewPropertyDescriptor> descriptors,
                               const std::string* selected, const std::string& container, const char* label_error) {
        std::optional<std::string> key, label;
        const ViewScope::State* toggled = nullptr;
        GridTrack made_width = GridTrack::fraction();
        bool made_disabled = false;
        bool valid = true;
        Entry made;
        made.module = modules.back();
        std::set<std::string, std::less<>> seen;
        for (const auto& property : node.properties) {
            const auto name = (property.event ? "on " : "") + property.name;
            const auto descriptor =
                std::find_if(descriptors.begin(), descriptors.end(), [&](const ViewPropertyDescriptor& candidate) {
                    return property.event == candidate.event && candidate.name == property.name;
                });
            if (!seen.insert(name).second) {
                report("view_property", property.span, "Set `" + name + "` once.");
                valid = false;
            } else if (descriptor == descriptors.end()) {
                report("view_property", property.span, node.kind + " has no `" + name + "`.");
                valid = false;
            } else if (name == "key") {
                key = identifier(property);
            } else if (name == "label") {
                label = literal(property);
                valid = labelled(property, label_error) && valid;
            } else if (name == "width") {
                auto track = tracks(property);
                if (track && track->size() == 1 && track->front().kind != GridTrack::Kind::automatic) {
                    made_width = track->front();
                } else {
                    if (track) report("view_value", property.value.span, "Give `width` points or an fr share.");
                    valid = false;
                }
            } else if (name == "wrap") {
                const auto value = typed<bool>(property, "a bool");
                made.wrap = value.value_or(true);
                valid = valid && value;
            } else if (name == "min_width") {
                const auto value = number(property);
                made.min_width = value.value_or(made.min_width);
                valid = valid && value;
            } else if (name == "expanded") {
                toggled = state(property, descriptor->states, descriptor->accepts);
                valid = valid && toggled;
            } else if (name == "disabled") {
                const auto value = typed<bool>(property, "a bool");
                made_disabled = value.value_or(false);
                valid = valid && value;
            } else if (name == "on activate") {
                made.activate = command(property);
                made.activated = property.value.span;
                valid = valid && made.activate;
            } else if (name == "icon") {
                const auto icon = literal(property);
                valid = icon && drawable(property, *icon) && valid;
                made.icon = icon.value_or("");
            } else if (name == "shortcut") {
                auto shortcut = literal(property);
                valid = valid && shortcut;
                made.shortcut = std::move(shortcut).value_or("");
            } else if (name == "checked" || name == "radio") {
                const auto value = typed<bool>(property, "a bool");
                if (name == "checked")
                    made.checked = value;
                else
                    made.radio = value.value_or(false);
                valid = valid && value;
            }
        }
        for (const auto& descriptor : descriptors)
            if (const auto name = (descriptor.event ? "on " : "") + std::string(descriptor.name);
                descriptor.required && !seen.contains(name)) {
                report("view_property", node.span, node.kind + " needs `" + name + "`.");
                valid = false;
            }
        made.expanded = toggled;
        made.width = made_width;
        made.disabled = made_disabled;
        if (node.kind == "MenuItem" && (seen.contains("checked") ? !node.children.empty() : seen.contains("radio"))) {
            report("view_property", node.span,
                   node.children.empty() ? "A MenuItem with `radio` needs `checked`."
                                         : "A MenuItem with a submenu has no `checked` or `radio`.");
            valid = false;
        }
        if (node.kind == "Option" || node.kind == "TableColumn") {
            if (!node.children.empty()) {
                report("view_property", node.children.front().span, node.kind + " holds no child elements.");
                valid = false;
            }
        } else if (node.kind == "MenuBarMenu" || node.kind == "MenuItem") {
            if (!node.children.empty()) made.submenu = node.children.front().span;
            ++depth; // A `for` around the entry repeats the entry, not what it holds.
            auto items = entries(node, "MenuItem", widget_table::menu_item_properties);
            --depth;
            if (items)
                made.items = std::move(*items);
            else
                valid = false;
        } else {
            // Hidden content is left out of a presentation, not removed, so the states of its components stay.
            const auto content = container + "/" + key.value_or("");
            if (presented_only &&
                ((toggled && !std::get<Signal<bool>>(*toggled).read()) || (selected && key && *key != *selected))) {
                if (!slots.empty()) place_slots(node.children);
                hold(content);
            } else {
                hiding.push_back(content);
                ++depth; // A `for` around the entry repeats the entry, not what it holds.
                children(node.children, made.panel);
                --depth;
                hiding.pop_back();
            }
        }
        if (!valid || !key || !label) return std::nullopt;
        made.key = std::move(*key);
        made.label = std::move(*label);
        return made;
    }
    // The entries of a Dropdown, ComboBox, RadioGroup, Tabs, Accordion, Table or menu, which holds only elements of this kind,
    // chosen and repeated by `if` and `for`.
    std::optional<std::vector<Entry>>
    entries(const Node& node, const char* kind,
            std::span<const ViewPropertyDescriptor> descriptors = widget_table::entry_properties,
            const std::string* selected = nullptr) {
        std::vector<Entry> made;
        bool valid = true;
        const auto container = container_of(node);
        const bool settled = each_entry(node, node.children, kind, [&](const Node& child) {
            if (child.kind == "MenuSeparator") {
                if (!child.properties.empty())
                    report("view_property", child.properties.front().span, "A MenuSeparator has no properties.");
                else if (!child.children.empty())
                    report("view_property", child.children.front().span, "MenuSeparator holds no child elements.");
                else
                    made.emplace_back().separator = true;
                valid = valid && child.properties.empty() && child.children.empty();
            } else if (auto composed = entry(child, descriptors, selected, container, label_code(node.kind, true)))
                made.push_back(std::move(*composed));
            else
                valid = false;
        });
        if (!valid || !settled) return std::nullopt;
        return made;
    }

    // A widget property as its descriptor reads it: absent, or present and converted, or present and rejected.
    struct Argument {
        const ViewPropertyDescriptor* descriptor;
        const Property* property = nullptr;
        std::variant<std::monostate, Value<std::string>, std::string, float, int, bool, Color, PlotRange,
                     const ViewScope::State*, CommandHandle, const ViewScope::Data*, std::vector<GridTrack>, GridTrack,
                     std::shared_ptr<const std::vector<ViewRecord>>, const std::function<Element()>*,
                     std::vector<std::string>>
            value;
    };
    // An element's widget properties in its descriptor's order, and whether every one is present where required
    // and converted.
    struct Arguments {
        std::vector<Argument> items;
        bool valid = true;
        const Argument& operator[](std::string_view name) const {
            return *std::find_if(items.begin(), items.end(),
                                 [&](const Argument& argument) { return argument.descriptor->name == name; });
        }
        template<class T> const T* get(std::string_view name) const { return std::get_if<T>(&(*this)[name].value); }
        template<class T> Signal<T> signal(std::string_view name) const {
            return std::get<Signal<T>>(**get<const ViewScope::State*>(name));
        }
    };
    // Converts a present property by its descriptor's type; false when it is rejected.
    bool convert(Argument& argument) {
        const auto& property = *argument.property;
        const auto& descriptor = *argument.descriptor;
        auto& out = argument.value;
        switch (descriptor.type) {
            case ViewValueType::text:
                if (auto value = text(property)) out = std::move(*value);
                break;
            case ViewValueType::string:
                if (auto value = literal(property)) out = std::move(*value);
                break;
            case ViewValueType::identifier:
                if (auto value = identifier(property)) out = std::move(*value);
                break;
            case ViewValueType::number:
                if (const auto value = number(property)) out = *value;
                break;
            case ViewValueType::whole:
                if (const auto value = whole(property)) out = *value;
                break;
            case ViewValueType::boolean:
                if (descriptor.states != ViewStateTypes::none && property.value.form == Written::Form::bind) {
                    if (const auto* found = state(property, descriptor.states, "a bool state")) out = found;
                } else if (const auto value = typed<bool>(property, "a bool"))
                    out = *value;
                break;
            case ViewValueType::keyword:
                if (auto value = word(property, descriptor.accepts)) out = std::move(*value);
                break;
            case ViewValueType::tracks:
                if (auto value = tracks(property)) out = std::move(*value);
                break;
            case ViewValueType::records:
                if (names_data(property)) {
                    if (const auto* value = data(property, descriptor.accepts)) out = value;
                } else if (auto value = records(property))
                    out = std::move(*value);
                break;
            case ViewValueType::track:
                if (auto value = tracks(property)) {
                    if (value->size() == 1)
                        out = value->front();
                    else
                        report("view_value", property.value.span, "Give `" + property.name + "` one Grid track.");
                }
                break;
            case ViewValueType::color:
                if (const auto value = color(property)) out = *value;
                break;
            case ViewValueType::range: {
                const auto& written = property.value;
                if (written.form == Written::Form::numbers && written.numbers.size() == 2 && !written.percent)
                    out = PlotRange{written.numbers[0], written.numbers[1]};
                else
                    report("view_value", written.span,
                           "Give `" + property.name + "` two numbers, the lowest and the highest.");
                break;
            }
            case ViewValueType::state:
                if (const auto* found = state(property, descriptor.states, descriptor.accepts)) out = found;
                break;
            case ViewValueType::command:
                if (auto found = command(property)) out = std::move(*found);
                break;
            case ViewValueType::data:
                if (const auto* found = data(property, descriptor.accepts)) out = found;
                break;
            case ViewValueType::element:
                if (const auto* found = host_element(property)) out = found;
                break;
            case ViewValueType::names:
                if (auto found = names(property)) out = std::move(*found);
                break;
            default:
                report("view_property", property.span,
                       "`" + property.name + "` has a type that only properties every element takes use.");
                break;
        }
        return out.index() != 0;
    }
    // The host data a present property names, of the C++ type it reads, read now.
    template<class T> std::optional<T> data(Arguments& arguments, std::string_view name, std::string_view type = {}) {
        const auto& argument = arguments[name];
        const auto* found = std::get_if<const ViewScope::Data*>(&argument.value);
        if (!found) return std::nullopt;
        const auto& written = argument.property->value;
        if ((*found)->type != std::type_index(typeid(T))) {
            if (checking) {
                arguments.valid = false;
                return std::nullopt;
            }
            report("view_name", written.span,
                   "'" + written.text + "' is not a " +
                       std::string(type.empty() ? argument.descriptor->accepts : type) + "; `" +
                       argument.property->name + "` reads one.");
            arguments.valid = false;
            return std::nullopt;
        }
        try {
            return static_cast<const Value<T>*>((*found)->value.get())->read();
        } catch (const ReactiveError& error) {
            auto diagnostic = error.diagnostic();
            diagnostic.byte_offset = written.span.begin;
            diagnostic.source = DiagnosticSource{{file(), written.span}, DiagnosticOrigin::value};
            errors.push_back(std::move(diagnostic));
            arguments.valid = false;
            return std::nullopt;
        }
    }
    // The decimal a view wrote as a number, such as 0.01 rather than the nearest double to 0.01f, so a NumberRange
    // keeps the decimal places the view gave it.
    static double decimal(float value) {
        std::array<char, 64> buffer{};
        const auto written = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        double read = value;
        if (written.ec == std::errc{}) (void)std::from_chars(buffer.data(), written.ptr, read);
        return read;
    }
    // A NumberRange's `min`, `max` and `step`, each its default where it is not written. A `double` state's keep the
    // digits a float would round.
    NumberRange limits(const Arguments& arguments, bool real) {
        NumberRange range;
        for (auto [name, field] :
             {std::pair{"min", &range.minimum}, std::pair{"max", &range.maximum}, std::pair{"step", &range.step}}) {
            const auto* number = arguments.get<float>(name);
            if (!number) continue;
            *field = decimal(*number);
            if (!real) continue;
            const auto& property = *arguments[name].property;
            if (property.value.form == Written::Form::numbers)
                *field = property.value.exact;
            else if (const auto value = typed<double>(property, "a number"); value && *value != double{*number})
                *field = *value;
        }
        return range;
    }
    // A whole number a converted number property holds, for an int Slider's range.
    std::optional<int> whole_of(const Arguments& arguments, std::string_view name) {
        const auto* value = arguments.get<float>(name);
        if (!value) return std::nullopt;
        if (std::floor(*value) == *value && std::abs(*value) <= 1e9f) return static_cast<int>(*value);
        report("view_value", arguments[name].property->value.span, "Give `" + std::string(name) + "` a whole number.");
        return std::nullopt;
    }

    // Whether a control's `disabled` property, false when absent, disables it.
    static bool disabled(const Arguments& arguments) {
        const auto* value = arguments.get<bool>("disabled");
        return value && *value;
    }

    // Composes an element: a component invocation, or a built-in kind validated through its descriptor and lowered
    // by its lowering.
    std::optional<Element> element(const Node& node, bool root = false);
    std::optional<Element> compose(const Node& node, bool root);

    using Lower = std::optional<Element> (ViewLoader::*)(const Node&, Props&&, Arguments&, bool root);
    std::optional<Element> lower_container(const Node& node, Props&& props, Arguments& arguments, bool) {
        // A shorthand is a Box whose layout it chooses itself, so an element of it does not choose that layout.
        const auto chosen = [&](std::string_view name) {
            return std::find_if(node.properties.begin(), node.properties.end(),
                                [&](const Property& property) { return !property.event && property.name == name; });
        };
        std::vector<std::string_view> fixed;
        if (node.kind == "Row" || node.kind == "Column") fixed = {"direction"};
        if (node.kind == "Stack" || node.kind == "Grid") fixed = {"display"};
        if (node.kind == "Center") fixed = {"justify", "align"};
        for (const auto name : fixed)
            if (const auto written = chosen(name); written != node.properties.end())
                report("view_property", written->span,
                       node.kind + " sets `" + std::string(name) + "` itself; write a Box to choose it.");
        if (checking && (node.kind == "Grid" || (node.kind == "Box" && props.style.display == Display::grid)))
            check_grid_tracks(node, props.style);
        std::vector<Element> composed;
        children(node.children, composed);
        return node.kind == "Box"       ? Box(std::move(composed), std::move(props))
               : node.kind == "Column"  ? Column(std::move(composed), std::move(props))
               : node.kind == "Row"     ? Row(std::move(composed), std::move(props))
               : node.kind == "Stack"   ? Stack(std::move(composed), std::move(props))
               : node.kind == "Grid"    ? Grid(std::move(composed), std::move(props))
               : node.kind == "Center"  ? Center(std::move(composed), std::move(props))
               : node.kind == "Surface" ? Surface(std::move(composed), std::move(props))
                                        : ScrollView(std::move(composed), std::move(props));
    }
    // The Grid track declarations that layout rejects whatever the host supplies, for a host-free check, at the
    // grid box's kind. A grid box with `classes` or `style` is skipped: a sheet rule or style can give its tracks.
    void check_grid_tracks(const Node& node, const StyleDeclarations& style) {
        if (std::any_of(node.properties.begin(), node.properties.end(), [](const Property& property) {
                return !property.event && (property.name == "classes" || property.name == "style");
            }))
            return;
        const SourceSpan at{node.span.begin, node.span.begin + node.kind.size()};
        const bool columns = style.grid_columns && !style.grid_columns->empty();
        const bool rows = style.grid_rows && !style.grid_rows->empty();
        const bool fill = style.grid_fill_columns.has_value();
        if (!columns && !fill && !style.grid_auto_columns)
            report("grid_tracks", at,
                   "Declare at least one Grid column with `grid_columns`, `grid_auto_columns` or `grid_fill_columns`.");
        if (columns && fill) report("grid_tracks", at, "Declare `grid_columns` or `grid_fill_columns`, not both.");
        if (fill && style.grid_auto_columns)
            report("grid_tracks", at, "Declare `grid_auto_columns` or `grid_fill_columns`, not both.");
        if (fill && !style.grid_auto_rows)
            report("grid_tracks", at,
                   "Declare `grid_auto_rows`, since `grid_fill_columns` leaves the row count to the Grid's width.");
        else if (!rows && !style.grid_auto_rows)
            report("grid_tracks", at,
                   "Declare at least one Grid row with `grid_rows`, or `grid_auto_rows` for rows added as children "
                   "need them.");
    }
    std::optional<Element> lower_card(const Node& node, Props&& props, Arguments& arguments, bool) {
        std::vector<Element> composed;
        children(node.children, composed);
        if (!arguments.valid) return std::nullopt;
        CardProps card{.node = std::move(props)};
        if (const auto* title = arguments.get<Value<std::string>>("title")) card.title = *title;
        return Card(std::move(composed), std::move(card));
    }
    std::optional<Element> lower_dialog(const Node& node, Props&& props, Arguments& arguments, bool root) {
        std::vector<Element> composed;
        children(node.children, composed);
        // The runtime keeps what opened a Dialog, and finds its panel and title, by its ID.
        if (!identified(node, props)) return std::nullopt;
        if (root) {
            report("view_property", node.span,
                   "A Dialog is a layer above other content: make the view's root a container, such as a Stack.");
            return std::nullopt;
        }
        if (!arguments.valid) return std::nullopt;
        const auto& close = *arguments.get<CommandHandle>("close");
        if (!close.arguments().empty()) {
            report("view_value", arguments["close"].property->value.span,
                   "A Dialog requests its close command without arguments; name one that needs none.");
            return std::nullopt;
        }
        return Dialog(*arguments.get<Value<std::string>>("title"), std::move(composed),
                      {.node = std::move(props), .open = *arguments.get<bool>("open"), .close = close.id()});
    }
    std::optional<Element> lower_floating_panel(const Node& node, Props&& props, Arguments& arguments, bool root) {
        std::vector<Element> composed;
        children(node.children, composed);
        // The runtime keeps where a FloatingPanel is, and finds its header and title, by its ID.
        if (!identified(node, props)) return std::nullopt;
        if (root) {
            report("view_property", node.span,
                   "A FloatingPanel is a layer above other content: make the view's root a container, such as a "
                   "Stack.");
            return std::nullopt;
        }
        if (!arguments.valid) return std::nullopt;
        const auto* close = arguments.get<CommandHandle>("close");
        if (close && !close->arguments().empty()) {
            report("view_value", arguments["close"].property->value.span,
                   "A FloatingPanel requests its close command without arguments; name one that needs none.");
            return std::nullopt;
        }
        (void)scope(panel_places_name); // Where the panel is, is read when it is lowered.
        return FloatingPanel(*arguments.get<Value<std::string>>("title"), std::move(composed),
                             {.node = std::move(props),
                              .open = *arguments.get<bool>("open"),
                              .close = close ? close->id() : std::string()});
    }
    std::optional<Element> lower_tooltip(const Node& node, Props&& props, Arguments& arguments, bool root) {
        std::vector<Element> composed;
        children(node.children, composed);
        if (root) {
            report("view_property", node.span,
                   "A Tooltip is a layer above other content: make the view's root a container, such as a Stack.");
            return std::nullopt;
        }
        if (!arguments.valid) return std::nullopt;
        const auto* text = arguments.get<Value<std::string>>("text");
        if ((text != nullptr) == !node.children.empty()) {
            report("view_property", node.span, "Give a Tooltip either `text` or children.");
            return std::nullopt;
        }
        TooltipProps tooltip{.node = std::move(props)};
        if (const auto* open = arguments.get<bool>("open")) tooltip.open = *open;
        tooltip.side = side(arguments);
        if (const auto* distance = arguments.get<float>("distance")) tooltip.gap = *distance;
        if (const auto* delay = arguments.get<float>("delay")) tooltip.delay = *delay;
        // An anchor written in a component's body names a control its body writes.
        auto anchor = qualified(*arguments.get<std::string>("anchor"));
        return text ? Tooltip(std::move(anchor), *text, std::move(tooltip))
                    : Tooltip(std::move(anchor), std::move(composed), std::move(tooltip));
    }
    std::optional<Element> lower_toolbar(const Node& node, Props&& props, Arguments& arguments, bool) {
        std::vector<Element> controls;
        const bool outer = std::exchange(in_toolbar, true);
        children(node.children, controls);
        in_toolbar = outer;
        if (!identified(node, props) || !arguments.valid) return std::nullopt;
        return Toolbar(*arguments.get<std::string>("label"), std::move(controls), std::move(props));
    }
    // Whether a command the runtime requests by itself, such as a menu's close command, takes no arguments.
    bool bare(const CommandHandle& command, SourceSpan span, const std::string& who) {
        if (command.arguments().empty()) return true;
        report("view_value", span, who + " without arguments; name one that needs none.");
        return false;
    }
    std::optional<Element> lower_menu_bar(const Node& node, Props&& props, Arguments& arguments, bool) {
        auto found = entries(node, "MenuBarMenu", widget_table::menu_bar_menu_properties);
        if (!identified(node, props) || !arguments.valid || !found) return std::nullopt;
        const std::function<std::vector<MenuBarItem>(std::vector<Entry>&)> items = [&](std::vector<Entry>& entries) {
            std::vector<MenuBarItem> made;
            for (auto& entry : entries) {
                if (entry.separator) {
                    made.push_back({.separator = true});
                    continue;
                }
                // A submenu that no item is chosen for, such as an empty list of recent files, has nothing to open.
                const bool vacant = entry.submenu && std::ranges::all_of(entry.items, &Entry::separator);
                if (vacant) entry.items.clear();
                made.push_back({.key = std::move(entry.key),
                                .label = std::move(entry.label),
                                .action = entry.activate->id(),
                                .disabled = entry.disabled || vacant,
                                .items = items(entry.items),
                                .arguments = entry.activate->arguments(),
                                .icon = std::move(entry.icon),
                                .shortcut = std::move(entry.shortcut),
                                .checked = entry.checked,
                                .radio = entry.radio});
            }
            return made;
        };
        std::vector<MenuBarMenu> menus;
        for (auto& menu : *found) {
            modules.push_back(menu.module); // Where a component that stands for it writes it.
            const bool plain = bare(*menu.activate, menu.activated, "A MenuBarMenu requests its command");
            modules.pop_back();
            if (!plain) return std::nullopt;
            menus.push_back({.key = std::move(menu.key),
                             .label = std::move(menu.label),
                             .action = menu.activate->id(),
                             .items = items(menu.items),
                             .disabled = menu.disabled});
        }
        MenuBarProps bar{.node = std::move(props)};
        if (const auto* open = arguments.get<std::string>("open"); open && !open->empty()) bar.open = *open;
        if (const auto* submenus = arguments.get<std::vector<std::string>>("submenus")) bar.submenus = *submenus;
        auto parts = MenuBar(*arguments.get<std::string>("label"), std::move(menus), std::move(bar));
        for (auto& menu : parts.menus) lists.push_back(std::move(menu));
        if (!list_owner) list_owner = {{modules.back(), node.span}};
        return std::move(parts.bar);
    }
    static PopupSide side(const Arguments& arguments) {
        const auto* side = arguments.get<std::string>("side");
        return !side || *side == "bottom" ? PopupSide::bottom
               : *side == "top"           ? PopupSide::top
               : *side == "left"          ? PopupSide::left
                                          : PopupSide::right;
    }
    std::optional<Element> lower_menu(const Node& node, Props&& props, Arguments& arguments, bool root) {
        auto found = entries(node, "MenuItem", widget_table::menu_item_properties);
        if (!identified(node, props)) return std::nullopt;
        if (root) {
            report("view_property", node.span,
                   "A " + node.kind +
                       " is a layer above other content: make the view's root a container, such as a Stack.");
            return std::nullopt;
        }
        const bool context = node.kind == "ContextMenu";
        const auto position = context && arguments.valid ? data<Point>(arguments, "at") : std::nullopt;
        if (!arguments.valid || !found) return std::nullopt;
        MenuActions actions;
        for (const auto& argument : arguments.items) {
            const auto* requested = std::get_if<CommandHandle>(&argument.value);
            if (!requested) continue;
            const auto name = std::string(argument.descriptor->name);
            if (!bare(*requested, argument.property->value.span,
                      "A " + node.kind + " requests its " + name + " command"))
                return std::nullopt;
            (name == "close" ? actions.close : actions.open) = requested->id();
        }
        std::vector<MenuItem> items;
        for (auto& item : *found) {
            if (item.separator) {
                items.push_back({.separator = true});
                continue;
            }
            if (item.submenu) {
                modules.push_back(item.module);
                report("view_property", *item.submenu, "Only a MenuItem of a MenuBar holds a submenu.");
                modules.pop_back();
                return std::nullopt;
            }
            items.push_back({.key = std::move(item.key),
                             .label = std::move(item.label),
                             .action = item.activate->id(),
                             .disabled = item.disabled,
                             .icon = std::move(item.icon),
                             .arguments = item.activate->arguments(),
                             .shortcut = std::move(item.shortcut),
                             .checked = item.checked,
                             .radio = item.radio});
        }
        PopupProps popup{.node = std::move(props), .open = *arguments.get<bool>("open")};
        auto label = *arguments.get<std::string>("label");
        // An anchor written in a component's body names an element its body writes.
        auto anchor = qualified(*arguments.get<std::string>(context ? "target" : "anchor"));
        if (context) {
            if (!position) return std::nullopt;
            return ContextMenu(std::move(label), std::move(anchor), *position, std::move(items), std::move(popup),
                               std::move(actions));
        }
        popup.side = side(arguments);
        if (const auto* distance = arguments.get<float>("distance")) popup.gap = *distance;
        return Menu(std::move(label), std::move(anchor), std::move(items), std::move(popup), std::move(actions));
    }
    // The pointer of the drag `name` reads: outer empty for a name that reads none, inner empty while nothing is dragged.
    std::optional<std::optional<Point>> dragged(Arguments& arguments, std::string_view name) {
        const auto* found = std::get_if<const ViewScope::Data*>(&arguments[name].value);
        const auto type = found ? (*found)->type : std::type_index(typeid(void));
        const auto pointer = [&]<class Drag>(const Drag*) -> std::optional<std::optional<Point>> {
            const auto drag = data<std::optional<Drag>>(arguments, name);
            if (!drag) return std::nullopt;
            return *drag ? std::optional((*drag)->position) : std::optional<Point>();
        };
        if (type == std::type_index(typeid(std::optional<TypedDrag>))) return pointer(static_cast<TypedDrag*>(nullptr));
        if (type == std::type_index(typeid(std::optional<CollectionDrag>)))
            return pointer(static_cast<CollectionDrag*>(nullptr));
        if (type == std::type_index(typeid(std::optional<DockDrag>))) return pointer(static_cast<DockDrag*>(nullptr));
        return data<std::optional<Point>>(arguments, name);
    }
    // Nothing while nothing is dragged.
    std::optional<Element> lower_drag_preview(const Node& node, Props&& props, Arguments& arguments, bool root) {
        if (root) {
            report("view_property", node.span,
                   "A DragPreview is a layer above other content: make the view's root a container, such as a Stack.");
            return std::nullopt;
        }
        const auto pointer = arguments.valid ? dragged(arguments, "drag") : std::nullopt;
        if (!checking && (!pointer || !*pointer)) return std::nullopt;
        std::vector<Element> composed;
        children(node.children, composed);
        if (!pointer || !*pointer) return std::nullopt;
        DragPreviewProps preview{.node = std::move(props)};
        if (const auto* offset = arguments.get<float>("offset")) preview.offset = *offset;
        return DragPreview(**pointer, std::move(composed), std::move(preview));
    }
    // Whether the element has the ID its generated parts need, reporting its absence.
    bool identified(const Node& node, const Props& props) {
        if (props.id) return true;
        if (std::none_of(node.properties.begin(), node.properties.end(),
                         [](const Property& property) { return property.name == "id"; }))
            report("view_property", node.span, node.kind + " needs `id`.");
        return false;
    }
    // The element as the host composed it: the view gives it nothing, so its IDs, styles and commands are the host's.
    std::optional<Element> lower_host_element(const Node& node, Props&& props, Arguments& arguments, bool) {
        for (const auto& property : node.properties)
            if (property.event || (property.name != "element" && property.name != "key"))
                report("view_property", property.span,
                       "A HostElement takes only `element` and, in a `for`, `key`; put it in a Box to give it `" +
                           property.name + "`.");
        for (const auto& child : node.children)
            if (is_width_layout(child))
                report("view_property", child.span,
                       "A HostElement takes no `width_layout`; put it in a Box to give it one.");
        if (props.id && std::ranges::none_of(node.properties, [](const auto& given) { return given.name == "id"; }))
            report("view_property", node.span,
                   "A HostElement keeps the IDs its host gives; put it in a Box to give its component an `id`.");
        if (!arguments.valid) return std::nullopt;
        // What the host's function reads can change unseen.
        ask_host();
        const auto& name = arguments["element"].property->value;
        const auto& composes = **arguments.get<const std::function<Element()>*>("element");
        if (!composes) {
            report("view_name", name.span, "The host's function for '" + name.text + "' is empty.");
            return std::nullopt;
        }
        try {
            return composes();
        } catch (const ReactiveError& error) {
            auto diagnostic = error.diagnostic();
            diagnostic.byte_offset = name.span.begin;
            diagnostic.source = DiagnosticSource{{file(), name.span}, DiagnosticOrigin::value};
            errors.push_back(std::move(diagnostic));
            return std::nullopt;
        }
    }
    std::optional<Element> lower_progress_bar(const Node& node, Props&& props, Arguments& arguments, bool) {
        if (!identified(node, props) || !arguments.valid) return std::nullopt;
        // The property's own double, since a float state's 0.9 is a little below nine tenths and would show 89%.
        const auto& property = *arguments["value"].property;
        const auto share = typed<double>(property, "a number");
        if (!share) return std::nullopt;
        std::optional<double> progress =
            *share == static_cast<double>(static_cast<float>(*share)) ? decimal(static_cast<float>(*share)) : *share;
        const auto flag = [&](std::string_view name, bool absent) {
            const auto* given = arguments.get<bool>(name);
            return given ? *given : absent;
        };
        if (flag("unknown", false)) {
            progress.reset();
        } else if (!(*progress >= 0 && *progress <= 1)) {
            report("view_value", property.value.span, "Give `value` a completed share from 0 to 1.");
            return std::nullopt;
        }
        return ProgressBar(*arguments.get<std::string>("label"), progress,
                           {.node = std::move(props), .show_value = flag("show_value", true)});
    }
    std::optional<Element> lower_notice(const Node& node, Props&& props, Arguments& arguments, bool) {
        if (!identified(node, props) || !arguments.valid) return std::nullopt;
        NoticeProps notice;
        if (const auto* severity = arguments.get<std::string>("severity")) {
            static constexpr std::array<std::string_view, 4> words{"info", "success", "warning", "error"};
            const auto found = std::find(words.begin(), words.end(), *severity);
            if (found == words.end()) {
                report("view_value", arguments["severity"].property->value.span,
                       "Give `severity` info, success, warning or error, not '" + *severity + "'.");
                return std::nullopt;
            }
            notice.severity = static_cast<ToastSeverity>(found - words.begin());
        }
        const auto& message = *arguments.get<std::string>("message");
        if (message.empty()) {
            report("toast_message", arguments["message"].property->value.span, "Give `message` a nonempty string.");
            return std::nullopt;
        }
        const auto* label = arguments.get<std::string>("action_label");
        const auto* action = arguments.get<CommandHandle>("action");
        if ((label && !label->empty()) != (action != nullptr)) {
            report("view_property", (label ? arguments["action_label"] : arguments["action"]).property->span,
                   "Give a Notice's action both `action_label`, a nonempty string, and `on action`, or neither.");
            return std::nullopt;
        }
        if (action) {
            notice.action_label = *label;
            notice.action = action->id();
            notice.action_arguments = action->arguments();
        }
        if (const auto* dismiss = arguments.get<CommandHandle>("dismiss")) {
            notice.dismiss_action = dismiss->id();
            notice.dismiss_arguments = dismiss->arguments();
        }
        notice.node = std::move(props);
        return Notice(message, std::move(notice));
    }
    std::optional<Element> lower_text(const Node&, Props&& props, Arguments& arguments, bool) {
        if (!arguments.valid) return std::nullopt;
        return Text(*arguments.get<Value<std::string>>("text"), std::move(props));
    }
    // Whether a control whose label may be empty is named by it or by `accessible_name`, which `name` receives.
    bool named(const Arguments& arguments, std::optional<Value<std::string>>& name) {
        const auto& given = arguments["accessible_name"];
        if (const auto* text = arguments.get<Value<std::string>>("accessible_name")) name = *text;
        return labelled(*(given.property ? given : arguments["label"]).property, "accessible_name");
    }
    // Whether markup a property holds is an SVG a vector_image paints, or empty for none. A problem is reported at its
    // byte of a string written here, and at the whole value of a name or an expression, whose value check_view, which
    // has no host, does not know.
    bool drawable(const Property& property, const std::string& svg) {
        const auto& written = property.value;
        const bool literal = written.form == Written::Form::string;
        if (svg.empty() || (checking && !literal)) return true;
        const auto parsed = kumihimo::detail::cached_svg_image(svg);
        for (const auto& diagnostic : parsed->diagnostics) {
            if (!literal || !diagnostic.byte_offset) {
                report(diagnostic.code.c_str(), written.span,
                       diagnostic.message + (diagnostic.byte_offset
                                                 ? " (SVG byte " + std::to_string(*diagnostic.byte_offset) + ")"
                                                 : std::string()));
                continue;
            }
            // A string holds a quote, a backslash or a line break only as a two-byte escape.
            const auto width = [&](std::size_t at) {
                return at < svg.size() && (svg[at] == '"' || svg[at] == '\\' || svg[at] == '\n') ? 2 : 1;
            };
            const auto end = std::min(*diagnostic.byte_offset, svg.size());
            auto begin = written.span.begin + 1;
            for (std::size_t at = 0; at < end; ++at) begin += width(at);
            report(diagnostic.code.c_str(), {begin, begin + width(end)}, diagnostic.message);
        }
        return static_cast<bool>(*parsed);
    }
    std::optional<Element> lower_icon(const Node&, Props&& props, Arguments& arguments, bool) {
        const auto* svg = arguments.get<std::string>("source");
        const bool drawn = !svg || drawable(*arguments["source"].property, *svg);
        const auto& given = arguments["accessible_name"];
        const bool named = !given.property || labelled(*given.property, "accessible_name");
        if (!arguments.valid || !named || !drawn) return std::nullopt;
        IconProps icon{.node = std::move(props)};
        if (const auto* name = arguments.get<Value<std::string>>("accessible_name")) icon.accessible_name = *name;
        return Icon(*svg, std::move(icon));
    }
    std::optional<Element> lower_button(const Node&, Props&& props, Arguments& arguments, bool) {
        std::optional<Value<std::string>> name;
        const auto* icon = arguments.get<std::string>("icon");
        const bool drawn = !icon || drawable(*arguments["icon"].property, *icon);
        if (!arguments.valid || !named(arguments, name) || !drawn) return std::nullopt;
        return Button(*arguments.get<Value<std::string>>("label"), *arguments.get<CommandHandle>("activate"),
                      {.node = std::move(props),
                       .disabled = disabled(arguments),
                       .icon = icon ? *icon : std::string(),
                       .accessible_name = std::move(name)});
    }
    // A Checkbox or Switch, whose `shown` property binds the state it changes or shows a value and requests a command.
    std::optional<Element> toggle(Props&& props, Arguments& arguments, std::string_view shown, const auto& compose) {
        std::optional<Value<std::string>> name;
        const auto *value = arguments[shown].property, *activate = arguments["activate"].property;
        const bool binds = value && value->value.form == Written::Form::bind;
        if (binds && activate) {
            report("view_property", activate->span,
                   "Bind `" + std::string(shown) +
                       "` to the state a person changes, or give it a value with "
                       "`on activate`, not both.");
            return std::nullopt;
        }
        if (value && !binds && !activate) {
            report("view_value", value->value.span,
                   "Bind `" + std::string(shown) +
                       "` to a state: `bind(<state>)`; or give `on activate`, the command "
                       "that changes what it shows.");
            return std::nullopt;
        }
        if (!arguments.valid || !named(arguments, name)) return std::nullopt;
        CheckboxProps control{
            .node = std::move(props), .disabled = disabled(arguments), .accessible_name = std::move(name)};
        const auto& label = *arguments.get<Value<std::string>>("label");
        if (binds) return compose(label, bind(arguments.signal<bool>(shown)), std::move(control));
        return compose(label, Value<bool>(*arguments.get<bool>(shown)), *arguments.get<CommandHandle>("activate"),
                       std::move(control));
    }
    std::optional<Element> lower_checkbox(const Node&, Props&& props, Arguments& arguments, bool) {
        return toggle(std::move(props), arguments, "checked",
                      [](auto&&... given) { return Checkbox(std::forward<decltype(given)>(given)...); });
    }
    std::optional<Element> lower_switch(const Node&, Props&& props, Arguments& arguments, bool) {
        return toggle(std::move(props), arguments, "on",
                      [](auto&&... given) { return Switch(std::forward<decltype(given)>(given)...); });
    }
    std::optional<Element> lower_text_input(const Node&, Props&& props, Arguments& arguments, bool) {
        if (!arguments.valid) return std::nullopt;
        return TextInput(*arguments.get<Value<std::string>>("label"), bind(arguments.signal<TextEditState>("value")),
                         {.node = std::move(props), .disabled = disabled(arguments)});
    }
    std::optional<Element> lower_search_box(const Node&, Props&& props, Arguments& arguments, bool) {
        if (!arguments.valid) return std::nullopt;
        const auto* placeholder = arguments.get<std::string>("placeholder");
        return SearchBox(*arguments.get<Value<std::string>>("label"), bind(arguments.signal<TextEditState>("value")),
                         {.node = std::move(props),
                          .disabled = disabled(arguments),
                          .placeholder = placeholder ? *placeholder : std::string()});
    }
    static constexpr bool holds_double(const Signal<double>&) { return true; }
    static constexpr bool holds_double(const Signal<float>&) { return false; }
    // Composes with the float or double state `value` binds.
    static Element decimal_state(const Arguments& arguments, const auto& compose) {
        const auto& value = **arguments.get<const ViewScope::State*>("value");
        if (const auto* real = std::get_if<Signal<double>>(&value)) return compose(*real);
        return compose(std::get<Signal<float>>(value));
    }
    std::optional<Element> lower_number_input(const Node&, Props&& props, Arguments& arguments, bool) {
        if (!arguments.valid) return std::nullopt;
        return decimal_state(arguments, [&](const auto& value) {
            return NumberInput(*arguments.get<Value<std::string>>("label"),
                               bind(arguments.signal<TextEditState>("draft")), bind(value),
                               limits(arguments, holds_double(value)), number_props(std::move(props), arguments));
        });
    }
    static NumberInputProps number_props(Props&& props, Arguments& arguments) {
        const auto* applies = arguments.get<bool>("apply_on_blur");
        return {.node = std::move(props), .disabled = disabled(arguments), .apply_on_blur = applies && *applies};
    }
    // A VectorInput's Component entries, each converted by the published component descriptors.
    std::optional<std::vector<BoundVectorComponent>> components(const Node& node) {
        std::vector<BoundVectorComponent> made;
        bool valid = true;
        const bool settled = each_entry(node, node.children, "Component", [&](const Node& child) {
            if (!child.children.empty()) {
                report("view_property", child.children.front().span, "Component holds no child elements.");
                valid = false;
            }
            std::optional<std::string> key, label;
            const ViewScope::State *draft = nullptr, *value = nullptr;
            std::set<std::string, std::less<>> seen;
            for (const auto& property : child.properties) {
                const auto name = (property.event ? "on " : "") + property.name;
                const auto* descriptor = std::find_if(
                    std::begin(widget_table::component_properties), std::end(widget_table::component_properties),
                    [&](const ViewPropertyDescriptor& candidate) { return !property.event && candidate.name == name; });
                if (!seen.insert(name).second) {
                    report("view_property", property.span, "Set `" + name + "` once.");
                    valid = false;
                } else if (descriptor == std::end(widget_table::component_properties)) {
                    report("view_property", property.span, "Component has no `" + name + "`.");
                    valid = false;
                } else if (name == "key") {
                    key = identifier(property);
                } else if (name == "label") {
                    label = literal(property);
                } else {
                    (name == "draft" ? draft : value) = state(property, descriptor->states, descriptor->accepts);
                }
            }
            for (const auto& descriptor : widget_table::component_properties)
                if (descriptor.required && !seen.contains(descriptor.name)) {
                    report("view_property", child.span, "Component needs `" + std::string(descriptor.name) + "`.");
                    valid = false;
                }
            if (!key || !label || !draft || !value) {
                valid = false;
                return;
            }
            const auto edited = bind(std::get<Signal<TextEditState>>(*draft));
            if (const auto* real = std::get_if<Signal<double>>(value))
                made.push_back({std::move(*key), std::move(*label), edited, bind(*real)});
            else
                made.push_back({std::move(*key), std::move(*label), edited, bind(std::get<Signal<float>>(*value))});
        });
        if (!valid || !settled) return std::nullopt;
        return made;
    }
    std::optional<Element> lower_vector_input(const Node& node, Props&& props, Arguments& arguments, bool) {
        auto parts = components(node);
        if (!arguments.valid || !parts) return std::nullopt;
        const auto range = limits(arguments, std::ranges::all_of(*parts, [](const BoundVectorComponent& part) {
                                      return std::holds_alternative<Binding<double>>(part.value);
                                  }));
        return VectorInput(*arguments.get<Value<std::string>>("label"), std::move(*parts), range,
                           number_props(std::move(props), arguments));
    }
    std::optional<Element> lower_slider(const Node&, Props&& props, Arguments& arguments, bool) {
        const auto* found = arguments.get<const ViewScope::State*>("value");
        std::optional<Value<std::string>> name;
        if (!found || !arguments["label"].property || !named(arguments, name)) return std::nullopt;
        const auto* flag = arguments.get<bool>("continuous");
        const bool continuous = flag && *flag;
        if (const auto* stops = std::get_if<Signal<int>>(*found)) {
            SliderRange range;
            for (auto [name, field] :
                 {std::pair{"min", &range.minimum}, std::pair{"max", &range.maximum}, std::pair{"step", &range.step}})
                if (arguments.get<float>(name)) {
                    if (const auto number = whole_of(arguments, name))
                        *field = *number;
                    else
                        arguments.valid = false;
                }
            if (!arguments.valid) return std::nullopt;
            return Slider(*arguments.get<std::string>("label"), bind(*stops), range,
                          {.node = std::move(props),
                           .disabled = disabled(arguments),
                           .continuous = continuous,
                           .accessible_name = std::move(name)});
        }
        if (!arguments.valid) return std::nullopt;
        return decimal_state(arguments, [&](const auto& value) {
            return Slider(*arguments.get<std::string>("label"), bind(value), limits(arguments, holds_double(value)),
                          {.node = std::move(props),
                           .disabled = disabled(arguments),
                           .continuous = continuous,
                           .accessible_name = std::move(name)});
        });
    }
    std::optional<Element> lower_tabs(const Node& node, Props&& props, Arguments& arguments, bool) {
        std::optional<std::string> selected;
        if (arguments.valid) selected = arguments.signal<std::string>("selected").read();
        auto tabs = entries(node, "Tab", widget_table::entry_properties, selected ? &*selected : nullptr);
        if (!arguments.valid || !tabs) return std::nullopt;
        std::vector<TabPanel> panels;
        for (auto& tab : *tabs)
            panels.emplace_back(std::move(tab.key), std::move(tab.label), std::move(tab.panel), tab.disabled);
        return Tabs(*arguments.get<std::string>("label"), bind(arguments.signal<std::string>("selected")),
                    std::move(panels), {.node = std::move(props), .disabled = disabled(arguments)});
    }
    std::optional<Element> lower_accordion(const Node& node, Props&& props, Arguments& arguments, bool) {
        auto sections = entries(node, "Section", widget_table::section_properties);
        if (!arguments.valid || !sections) return std::nullopt;
        std::vector<BoundAccordionSection> made;
        for (auto& section : *sections)
            made.push_back({std::move(section.key), std::move(section.label),
                            bind(std::get<Signal<bool>>(*section.expanded)), std::move(section.panel),
                            section.disabled});
        return Accordion(std::move(made), {.node = std::move(props), .disabled = disabled(arguments)});
    }
    std::optional<Element> lower_choice(const Node& node, Props&& props, Arguments& arguments, bool) {
        auto options = entries(node, "Option");
        const bool commands = node.kind == "ComboBox" && !arguments["selected"].property;
        if ((node.kind == "ComboBox" && !chooses(node, arguments)) || !arguments.valid || !options) return std::nullopt;
        auto title = *arguments.get<std::string>("label");
        const auto place = [&](ComboBoxParts parts) {
            lists.push_back(std::move(parts.list));
            if (!list_owner) list_owner = {{modules.back(), node.span}};
            return std::move(parts.field);
        };
        if (commands) {
            (void)scope(
                open_list_name); // Which list the runtime keeps open is read when the field and list are lowered.
            std::vector<ComboBoxOption> choices;
            for (auto& option : *options)
                choices.push_back(
                    {.key = std::move(option.key), .label = std::move(option.label), .disabled = option.disabled});
            return place(ComboBox(std::move(title), *arguments.get<std::string>("selection"), std::move(choices),
                                  *arguments.get<CommandHandle>("select"),
                                  {.node = std::move(props), .disabled = disabled(arguments)}));
        }
        const auto key = bind(arguments.signal<std::string>("selected"));
        const auto open = bind(arguments.signal<bool>("open"));
        if (node.kind == "Dropdown") {
            std::vector<DropdownOption> choices;
            for (auto& option : *options)
                choices.push_back(
                    {.key = std::move(option.key), .label = std::move(option.label), .disabled = option.disabled});
            return Dropdown(std::move(title), key, std::move(choices), open,
                            {.node = std::move(props), .disabled = disabled(arguments)});
        }
        std::vector<ComboBoxOption> choices;
        for (auto& option : *options)
            choices.push_back(
                {.key = std::move(option.key), .label = std::move(option.label), .disabled = option.disabled});
        return place(ComboBox(std::move(title), key, std::move(choices), open,
                              {.node = std::move(props), .disabled = disabled(arguments)}));
    }
    // Whether a ComboBox binds its selected key and open state, or shows a key and requests a command with it.
    bool chooses(const Node& node, const Arguments& arguments) {
        const auto given = [&](std::string_view name) { return arguments[name].property; };
        const auto refuse = [&](const Property* property, const char* message) {
            report("view_property", property ? property->span : node.span, message);
            return false;
        };
        if (given("selected")) {
            for (const auto* other : {given("selection"), given("select")})
                if (other)
                    return refuse(other, "Give a ComboBox `selected` with `open`, which bind its states, or "
                                         "`selection` with `on select`, which shows a key and requests a command.");
            return given("open") || refuse(nullptr, "ComboBox needs `open` with `selected`.");
        }
        if (given("open"))
            return refuse(given("open"), "`open` goes with `selected`; the runtime keeps the open list of a ComboBox "
                                         "with `selection`.");
        if (!given("selection") && !given("select"))
            return refuse(nullptr, "ComboBox needs `selected` with `open`, or `selection` with `on select`.");
        if (!given("select")) return refuse(nullptr, "ComboBox needs `on select` with `selection`.");
        return given("selection") || refuse(nullptr, "ComboBox needs `selection` with `on select`.");
    }
    std::optional<Element> lower_color_picker(const Node& node, Props&& props, Arguments& arguments, bool) {
        if (!arguments.valid) return std::nullopt;
        auto parts = ColorPicker(*arguments.get<std::string>("label"), bind(arguments.signal<HsvColor>("value")),
                                 bind(arguments.signal<bool>("open")),
                                 {.node = std::move(props), .disabled = disabled(arguments)});
        lists.push_back(std::move(parts.panel));
        if (!list_owner) list_owner = {{modules.back(), node.span}};
        return std::move(parts.field);
    }
    std::optional<Element> lower_radio_group(const Node& node, Props&& props, Arguments& arguments, bool) {
        auto options = entries(node, "Option");
        if (!arguments.valid || !options) return std::nullopt;
        std::vector<RadioOption> choices;
        for (auto& option : *options)
            choices.push_back(
                {.key = std::move(option.key), .label = std::move(option.label), .disabled = option.disabled});
        if (const auto* orientation = arguments.get<std::string>("orientation");
            orientation && *orientation == "horizontal")
            props.style.direction = FlexDirection::row;
        return RadioGroup(*arguments.get<std::string>("label"), bind(arguments.signal<std::string>("selected")),
                          std::move(choices), {.node = std::move(props), .disabled = disabled(arguments)});
    }
    std::optional<Element> lower_split_pane(const Node& node, Props&& props, Arguments& arguments, bool) {
        const auto before = errors.size();
        std::vector<Element> panes;
        children(node.children, panes);
        if (panes.size() != 2 && errors.size() == before)
            report("view_property", node.span, node.kind + " holds exactly two panes.");
        if (!arguments.valid || panes.size() != 2) return std::nullopt;
        SplitPaneProps split{.node = std::move(props), .disabled = disabled(arguments)};
        if (const auto* label = arguments.get<std::string>("label")) split.label = *label;
        if (const auto* minimum = arguments.get<float>("min_first")) split.limits.minimum_first = *minimum;
        if (const auto* minimum = arguments.get<float>("min_second")) split.limits.minimum_second = *minimum;
        if (const auto* handle = arguments.get<float>("handle_size")) split.limits.handle_size = *handle;
        const auto size = bind(arguments.signal<float>("size"));
        return node.kind == "HorizontalSplitPane"
                   ? HorizontalSplitPane(std::move(panes[0]), std::move(panes[1]), size, std::move(split))
                   : VerticalSplitPane(std::move(panes[0]), std::move(panes[1]), size, std::move(split));
    }
    std::optional<Element> lower_scrollbar(const Node& node, Props&& props, Arguments& arguments, bool) {
        if (!arguments.valid) return std::nullopt;
        // A target written in a component's body names the scroll box its body writes.
        const auto box_id = qualified(*arguments.get<std::string>("target"));
        ask_host();
        const auto& find = bound.scroll_boxes_ ? bound.scroll_boxes_ : fallback.scroll_boxes_;
        const auto box = find ? find(box_id).value_or(ScrollBox{}) : ScrollBox{};
        const auto* hovered = arguments.get<bool>("hovered");
        const auto* focused = arguments.get<bool>("focused");
        ScrollbarProps bar{.node = std::move(props),
                           .target = box_id,
                           .disabled = disabled(arguments),
                           .hovered = hovered && *hovered,
                           .focused = focused && *focused};
        const auto& title = *arguments.get<std::string>("label");
        const auto& requested = *arguments.get<CommandHandle>("activate");
        return node.kind == "VerticalScrollbar"
                   ? VerticalScrollbar(title, box.viewport.height, box.geometry, requested, std::move(bar))
                   : HorizontalScrollbar(title, box.viewport.width, box.geometry, requested, std::move(bar));
    }
    // What a VirtualGrid's and a Table's virtual rows share: how they were last laid out, and what they realize next.
    template<class Virtual>
    void realize_near(Virtual& made, const std::optional<std::string>& id, const Arguments& arguments) {
        ask_host();
        const auto& find = bound.virtual_layouts_ ? bound.virtual_layouts_ : fallback.virtual_layouts_;
        if (find && id) made.layout = find(*id);
        if (const auto* estimate = arguments.get<float>("estimate")) made.estimate = *estimate;
        if (const auto* overscan = arguments.get<int>("overscan"))
            made.overscan =
                *overscan < 0 ? std::numeric_limits<std::size_t>::max() : static_cast<std::size_t>(*overscan);
        if (const auto* follow = arguments.get<bool>("follow_end")) made.follow_end = *follow;
        const auto load = [&](const char* event, const char* more) {
            const auto* requested = arguments.get<CommandHandle>(event);
            const auto* remains = arguments.get<bool>(more);
            return requested && (!remains || *remains) ? std::optional(*requested) : std::nullopt;
        };
        made.loading = {load("load_before", "more_before"), load("load_after", "more_after")};
    }
    // One `for` over one element, which is composed only for the items the grid realizes; every item's key is read.
    std::optional<Element> lower_virtual_grid(const Node& node, Props&& props, Arguments& arguments, bool) {
        const auto* loop = node.children.size() == 1 ? &node.children.front() : nullptr;
        if (!loop || loop->shape != Node::Shape::loop || loop->children.size() != 1 ||
            loop->children.front().shape != Node::Shape::element || loop->children.front().kind == "Slot") {
            report("view_property", loop ? loop->span : node.span,
                   "Give a VirtualGrid one `for` that repeats one element, such as a Column of what an item shows.");
            return std::nullopt;
        }
        if (checking) {
            std::vector<Element> composed;
            children(node.children, composed);
            return std::nullopt;
        }
        const auto list_items = list(*loop);
        if (!arguments.valid || !list_items) return std::nullopt;
        const auto* records = records_of(*list_items);
        const auto* strings = strings_of(*list_items);
        const auto* declared = records ? typed_records(loop->collection) : nullptr;
        const auto& body = loop->children.front();
        const auto key = std::ranges::find_if(
            body.properties, [](const Property& property) { return !property.event && property.name == "key"; });
        if (records && key == body.properties.end()) {
            report("view_property", body.span,
                   body.kind + " needs `key`: `for " + loop->variable + " in " + loop->collection +
                       "` repeats over records, which keys tell apart.");
            return std::nullopt;
        }
        const auto with_item = [&](std::size_t i, const auto& work) {
            if (records) return with_record(*loop, (*records)[i], declared, work);
            locals.push_back({loop->variable, Scalar((*strings)[i])});
            work();
            locals.pop_back();
        };
        const auto* label_field = arguments.get<std::string>("item_label");
        // Named by the list itself, so each use of a component keeps the items of its own.
        const auto list_name = passed_on(loop->collection, Reach::list).value_or(loop->collection);
        const auto make = [&]() -> std::optional<std::vector<VirtualItem>> {
            // What follows is as true of the same list the next time, so it is checked only here.
            (void)scope(list_name);
            if (!distinct(*list_items, *loop) || (declared && !conforms(*records, *declared, *loop)))
                return std::nullopt;
            const auto count = records ? records->size() : strings->size();
            std::vector<VirtualItem> items;
            items.reserve(count);
            std::unordered_set<std::string> keys;
            for (std::size_t i = 0; i < count; ++i) {
                VirtualItem item{.key = strings ? (*strings)[i] : std::string(), .label = {}};
                bool valid = true;
                if (key != body.properties.end())
                    with_item(i, [&] {
                        const auto value = scalar(*key);
                        if (value && std::holds_alternative<bool>(*value))
                            report("view_value", key->value.span, "Give `key` a string or a number, not a bool.");
                        valid = value && !std::holds_alternative<bool>(*value);
                        if (valid) item.key = shown(*value);
                    });
                if (valid && !keys.insert(item.key).second) {
                    report("view_value", key == body.properties.end() ? loop->span : key->value.span,
                           "Give each element `for " + loop->variable + " in " + loop->collection +
                               "` repeats its own key; '" + item.key + "' repeats.");
                    valid = false;
                }
                if (valid && label_field && records) {
                    const auto found = (*records)[i].find(*label_field);
                    if (found == (*records)[i].end())
                        report("view_value", arguments["item_label"].property->value.span,
                               "A record of `" + loop->collection + "` has no `" + *label_field + "` field.");
                    valid = found != (*records)[i].end();
                    if (valid) item.label = shown(found->second);
                }
                if (!valid) return std::nullopt;
                items.push_back(std::move(item));
            }
            return items;
        };
        std::vector<std::string> from{list_name};
        if (label_field) from.push_back(*label_field);
        auto items = rows_from<VirtualItem>(node, std::move(from), make);
        if (!items) return std::nullopt;
        VirtualGridProps grid{.node = std::move(props)};
        if (const auto* columns = arguments.get<int>("columns"))
            grid.columns = static_cast<std::size_t>(std::max(*columns, 0));
        if (const auto* width = arguments.get<float>("min_item_width")) grid.min_item_width = *width;
        realize_near(grid, grid.node.id, arguments);
        grid.column_gap = grid.node.style.column_gap.value_or(0.f);
        grid.row_gap = grid.node.style.row_gap.value_or(0.f);
        // What the grid composes now stands when a modifier composes the grid again, after this composition ended.
        struct Realized {
            bool composing = true;
            std::map<std::size_t, Element> elements;
        };
        const auto realized = std::make_shared<Realized>();
        repetitions.push_back({loop, depth, records != nullptr, {}});
        auto made = VirtualGrid(
            *arguments.get<std::string>("label"), std::move(*items),
            [&, realized](std::size_t i) {
                if (const auto found = realized->elements.find(i); found != realized->elements.end())
                    return found->second;
                if (!realized->composing) return Box({});
                std::vector<Element> composed;
                with_item(i, [&] { children(loop->children, composed); });
                auto element = composed.empty() ? Box({}) : std::move(composed.front());
                realized->elements.emplace(i, element);
                return element;
            },
            std::move(grid));
        repetitions.pop_back();
        realized->composing = false;
        return made;
    }
    std::optional<Element> lower_table(const Node& node, Props&& props, Arguments& arguments, bool) {
        auto columns = entries(node, "TableColumn", widget_table::column_properties);
        const auto* rows = arguments.get<std::shared_ptr<const std::vector<ViewRecord>>>("rows");
        const auto* row_key = arguments["row_key"].property;
        const bool hosted = arguments.get<const ViewScope::Data*>("rows") != nullptr;
        if (hosted && row_key) {
            report("view_property", row_key->span,
                   "The rows of `" + arguments["rows"].property->value.text +
                       "` have their keys; `row_key` names the field of a list of records.");
            arguments.valid = false;
        } else if (rows && !row_key) {
            report("view_property", node.span, "Table needs `row_key` to tell the records of `rows` apart.");
            arguments.valid = false;
        }
        // The host's rows are shared between compositions, so only those near the viewport are looked at again.
        const auto host_rows = data<SharedRows<TableRow>>(arguments, "rows", "SharedRows<TableRow>");
        if (!arguments.valid || !columns || (!rows && !host_rows)) return std::nullopt;
        std::vector<TableColumn> made_columns;
        for (auto& column : *columns)
            made_columns.push_back(
                {std::move(column.key), std::move(column.label), column.width, column.wrap, column.min_width});
        const auto* striped = arguments.get<bool>("striped");
        const auto& label = *arguments.get<std::string>("label");
        TableProps table{.node = std::move(props), .striped = striped && *striped};
        if (const auto* near = arguments.get<bool>("virtual_rows"); near && *near)
            realize_near(table.virtual_rows.emplace(), table.node.id, arguments);
        if (const auto* columns_near = arguments.get<bool>("virtual_columns")) table.virtual_columns = *columns_near;
        if (arguments["widths"].property) table.widths = bind(arguments.signal<ColumnWidths>("widths"));
        const auto compose = [&](SharedRows<TableRow> shown_rows) {
            if (arguments["selected"].property)
                return Table(label, bind(arguments.signal<std::string>("selected")), std::move(made_columns),
                             std::move(shown_rows), std::move(table));
            return Table(label, std::move(made_columns), std::move(shown_rows), std::move(table));
        };
        if (host_rows) return compose(*host_rows);
        const auto& key = *arguments.get<std::string>("row_key");
        const auto span = arguments["rows"].property->value.span;
        // A field a record lacks is located at `rows`; a host-free check, whose records are stand-ins, shows it empty.
        const auto field = [&](const ViewRecord& record, const std::string& name) -> std::optional<std::string> {
            if (const auto found = record.find(name); found != record.end()) return shown(found->second);
            if (checking) return std::string(name == key ? "row" : "");
            report("view_value", span, "A record of `rows` has no `" + name + "` field.");
            return std::nullopt;
        };
        // Named by the list itself, so each use of a component keeps the rows of its own.
        const auto& written_rows = arguments["rows"].property->value.text;
        const auto list_name = passed_on(written_rows, Reach::list).value_or(written_rows);
        const auto make = [&]() -> std::optional<std::vector<TableRow>> {
            (void)scope(list_name);
            std::vector<TableRow> made_rows;
            made_rows.reserve((*rows)->size());
            for (const auto& record : **rows) {
                auto row_key = field(record, key);
                if (!row_key) return std::nullopt;
                TableRow row{.key = std::move(*row_key)};
                for (const auto& column : made_columns) {
                    auto cell = field(record, column.key);
                    if (!cell) return std::nullopt;
                    row.cells.push_back(std::move(*cell));
                }
                made_rows.push_back(std::move(row));
            }
            return made_rows;
        };
        std::vector<std::string> fields{list_name, key};
        for (const auto& column : made_columns) fields.push_back(column.key);
        auto made_rows = rows_from<TableRow>(node, std::move(fields), make);
        if (!made_rows) return std::nullopt;
        return compose(std::move(*made_rows));
    }
    // Whether a TreeView's or TreeTable's selection and commands go together.
    bool selects(const Node& node, const Arguments& arguments) {
        const auto *selected = arguments["selected"].property, *selection = arguments["selection"].property;
        if (selected && selection) {
            report("view_property", selection->span, "Give a " + node.kind + " `selected` or `selection`, not both.");
            return false;
        }
        if (selected && arguments.get<CommandHandle>("select")) {
            report("view_property", arguments["select"].property->span,
                   "`selected` already gives the rows what they request; read the key with `selection` to request a "
                   "command instead.");
            return false;
        }
        if (const auto* toggle = arguments.get<CommandHandle>("toggle"); toggle && !toggle->arguments().empty()) {
            report("view_property", arguments["toggle"].property->span,
                   "Expanding a row passes no arguments; give `on toggle` a command without them.");
            return false;
        }
        return true;
    }
    // Reads what a TreeView's and a TreeTable's properties share, then composes `make` with their selection.
    template<class TreeProps, class Make>
    Element lower_tree(TreeProps tree, const Arguments& arguments, const Make& make) {
        if (const auto* near = arguments.get<bool>("virtual_rows"); near && *near)
            realize_near(tree.virtual_rows.emplace(), tree.node.id, arguments);
        if (const auto* select = arguments.get<CommandHandle>("select")) tree.select = *select;
        if (const auto* toggle = arguments.get<CommandHandle>("toggle")) tree.toggle = *toggle;
        if (const auto* striped = arguments.get<bool>("striped")) tree.striped = *striped;
        if (arguments["selected"].property)
            return make(bind(arguments.signal<std::string>("selected")), std::move(tree));
        if (const auto* keys = arguments.get<std::vector<std::string>>("selection"))
            return make(MultipleSelection{*keys}, std::move(tree));
        return make(std::optional<std::string>(), std::move(tree));
    }
    // The rows are the host's, shared between compositions, so only those near the viewport are looked at again.
    std::optional<Element> lower_tree_view(const Node& node, Props&& props, Arguments& arguments, bool) {
        const auto rows = data<SharedRows<TreeItem>>(arguments, "rows");
        if (!selects(node, arguments) || !arguments.valid || !rows) return std::nullopt;
        return lower_tree(CollectionProps{.node = std::move(props), .disabled = disabled(arguments)}, arguments,
                          [&](auto selection, CollectionProps tree) {
                              return TreeView(*arguments.get<std::string>("label"), std::move(selection), *rows,
                                              std::move(tree));
                          });
    }
    std::optional<Element> lower_tree_table(const Node& node, Props&& props, Arguments& arguments, bool) {
        auto columns = entries(node, "TableColumn", widget_table::column_properties);
        const auto rows = data<SharedRows<TreeTableRow>>(arguments, "rows");
        if (!selects(node, arguments) || !arguments.valid || !columns || !rows) return std::nullopt;
        std::vector<TableColumn> made_columns;
        for (auto& column : *columns)
            made_columns.push_back(
                {std::move(column.key), std::move(column.label), column.width, column.wrap, column.min_width});
        TreeTableProps table{.node = std::move(props), .disabled = disabled(arguments)};
        if (const auto* indent = arguments.get<float>("indent")) table.indent = *indent;
        if (const auto* near = arguments.get<bool>("virtual_columns")) table.virtual_columns = *near;
        if (arguments["widths"].property) table.widths = bind(arguments.signal<ColumnWidths>("widths"));
        return lower_tree(std::move(table), arguments, [&](auto selection, TreeTableProps tree) {
            return TreeTable(*arguments.get<std::string>("label"), std::move(selection), std::move(made_columns), *rows,
                             std::move(tree));
        });
    }
    std::optional<Element> lower_external_texture(const Node& node, Props&& props, Arguments& arguments, bool) {
        std::vector<Element> overlay;
        children(node.children, overlay);
        if (!arguments.valid) return std::nullopt;
        ExternalTextureProps texture{.node = std::move(props)};
        if (const auto* fit = arguments.get<std::string>("fit"))
            texture.fit = *fit == "contain" ? ExternalTextureFit::contain
                          : *fit == "cover" ? ExternalTextureFit::cover
                                            : ExternalTextureFit::fill;
        return ExternalTextureView(*arguments.get<std::string>("label"), *arguments.get<std::string>("texture"),
                                   std::move(overlay), std::move(texture));
    }
    std::optional<Element> lower_line_plot(const Node&, Props&& props, Arguments& arguments, bool) {
        auto series = data<std::vector<PlotSeries>>(arguments, "series");
        LinePlotProps plot{.node = std::move(props)};
        if (auto keys = data<std::vector<std::uint64_t>>(arguments, "keys")) plot.keys = std::move(*keys);
        if (auto references = data<std::vector<PlotReference>>(arguments, "references"))
            plot.references = std::move(*references);
        if (const auto* unit = arguments.get<std::string>("unit")) plot.unit = *unit;
        if (const auto* width = arguments.get<float>("area_width")) plot.width = *width;
        if (const auto* height = arguments.get<float>("area_height")) plot.height = *height;
        if (const auto* range = arguments.get<PlotRange>("range")) plot.range = *range;
        for (const auto* name : {"capacity", "selected"})
            if (const auto* value = arguments.get<int>(name); value && *value < 0) {
                report("view_value", arguments[name].property->value.span,
                       "Give `" + std::string(name) + "` a whole number of at least 0.");
                arguments.valid = false;
            }
        if (const auto* capacity = arguments.get<int>("capacity")) plot.capacity = static_cast<std::size_t>(*capacity);
        if (const auto* selected = arguments.get<int>("selected"))
            plot.selected = static_cast<std::uint64_t>(*selected);
        if (!arguments.valid || !series) return std::nullopt;
        return LinePlot(*arguments.get<std::string>("label"), std::move(*series), std::move(plot));
    }
};

namespace {

struct Lowering {
    std::string_view kind;
    detail::ViewLoader::Lower lower;
};
using Loader = detail::ViewLoader;
// One lowering per built-in kind, in the order of its descriptor.
constexpr Lowering lowerings[] = {
    {"Box", &Loader::lower_container},
    {"Column", &Loader::lower_container},
    {"Row", &Loader::lower_container},
    {"ScrollView", &Loader::lower_container},
    {"Stack", &Loader::lower_container},
    {"Grid", &Loader::lower_container},
    {"Center", &Loader::lower_container},
    {"Surface", &Loader::lower_container},
    {"Card", &Loader::lower_card},
    {"Dialog", &Loader::lower_dialog},
    {"FloatingPanel", &Loader::lower_floating_panel},
    {"Tooltip", &Loader::lower_tooltip},
    {"DragPreview", &Loader::lower_drag_preview},
    {"Toolbar", &Loader::lower_toolbar},
    {"MenuBar", &Loader::lower_menu_bar},
    {"Menu", &Loader::lower_menu},
    {"ContextMenu", &Loader::lower_menu},
    {"Text", &Loader::lower_text},
    {"Icon", &Loader::lower_icon},
    {"Button", &Loader::lower_button},
    {"Checkbox", &Loader::lower_checkbox},
    {"Switch", &Loader::lower_switch},
    {"TextInput", &Loader::lower_text_input},
    {"SearchBox", &Loader::lower_search_box},
    {"NumberInput", &Loader::lower_number_input},
    {"VectorInput", &Loader::lower_vector_input},
    {"Slider", &Loader::lower_slider},
    {"Tabs", &Loader::lower_tabs},
    {"Accordion", &Loader::lower_accordion},
    {"Dropdown", &Loader::lower_choice},
    {"ComboBox", &Loader::lower_choice},
    {"RadioGroup", &Loader::lower_radio_group},
    {"ColorPicker", &Loader::lower_color_picker},
    {"HorizontalSplitPane", &Loader::lower_split_pane},
    {"VerticalSplitPane", &Loader::lower_split_pane},
    {"VerticalScrollbar", &Loader::lower_scrollbar},
    {"HorizontalScrollbar", &Loader::lower_scrollbar},
    {"Table", &Loader::lower_table},
    {"TreeView", &Loader::lower_tree_view},
    {"TreeTable", &Loader::lower_tree_table},
    {"VirtualGrid", &Loader::lower_virtual_grid},
    {"ExternalTextureView", &Loader::lower_external_texture},
    {"HostElement", &Loader::lower_host_element},
    {"ProgressBar", &Loader::lower_progress_bar},
    {"Notice", &Loader::lower_notice},
    {"LinePlot", &Loader::lower_line_plot},
};
constexpr bool lowerings_match() {
    if (std::size(lowerings) != std::size(widget_table::widgets)) return false;
    for (std::size_t i = 0; i < std::size(lowerings); ++i)
        if (lowerings[i].kind != widget_table::widgets[i].kind) return false;
    return true;
}
static_assert(lowerings_match(), "Every built-in kind needs one lowering, in its descriptor's order");

} // namespace

std::optional<Element> detail::ViewLoader::element(const Node& node, bool root) {
    if (!memo || !locals.empty() || !active.empty() || !slots.empty() || !repetitions.empty() || placing > 0)
        return compose(node, root);
    if (const auto found = memo->kept.find(&node); found != memo->kept.end()) {
        const auto& kept = found->second;
        for (auto* name : kept.names) memo->refresh(*name, bound, fallback);
        // An instance that left meanwhile starts afresh, and one composed elsewhere already is a repeat to report.
        const auto live = [&](const ViewMemo::Instance& instance) {
            const auto& store = *instances->states_;
            return !store.claimed(instance.path) &&
                   std::all_of(instance.states.begin(), instance.states.end(), [&](const auto& state) {
                       return store.serial(instance.path, state.first) == state.second;
                   });
        };
        if (std::all_of(kept.instances.begin(), kept.instances.end(), live) &&
            expanded + kept.expanded <= max_document_nodes &&
            std::all_of(kept.names.begin(), kept.names.end(),
                        [&](const auto* name) { return name->changed <= kept.composition; })) {
            expanded += kept.expanded;
            memo->read.insert(memo->read.end(), kept.names.begin(), kept.names.end());
            for (const auto& instance : kept.instances) {
                (void)instances->states_->claim(instance.path);
                for (const auto& [name, serial] : instance.states)
                    (void)instances->states_->reuse({instance.path, name}, serial, instance.within);
            }
            memo->instances.insert(memo->instances.end(), kept.instances.begin(), kept.instances.end());
            for (const auto& content : kept.hidden) hold(content);
            return kept.element;
        }
        memo->kept.erase(found);
    }
    const auto first = static_cast<std::ptrdiff_t>(memo->read.size());
    const auto before = expanded;
    const auto first_instance = static_cast<std::ptrdiff_t>(memo->instances.size());
    const auto first_hidden = static_cast<std::ptrdiff_t>(memo->hidden.size());
    const auto reported = errors.size(), layers = lists.size();
    auto made = compose(node, root);
    // A ComboBox's list or a ColorPicker's panel stands beside its field, so its container is kept instead.
    if (!made || errors.size() != reported || lists.size() != layers) return made;
    std::vector<ViewMemo::Name*> names(memo->read.begin() + first, memo->read.end());
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    made = reusable_element(std::move(*made));
    memo->kept.insert_or_assign(&node, ViewMemo::Kept{*made,
                                                      std::move(names),
                                                      {memo->instances.begin() + first_instance, memo->instances.end()},
                                                      {memo->hidden.begin() + first_hidden, memo->hidden.end()},
                                                      memo->composition,
                                                      expanded - before});
    return made;
}

std::optional<Element> detail::ViewLoader::compose(const Node& node, bool root) {
    const auto given_id = std::exchange(root_id, std::nullopt);
    if (++expanded > max_document_nodes) {
        if (expanded == max_document_nodes + 1)
            report("view_size", node.span,
                   "Keep the composed view within " + std::to_string(max_document_nodes) + " elements.");
        return std::nullopt;
    }
    keyed(node);
    struct Nested {
        std::size_t& depth;
        explicit Nested(std::size_t& depth) : depth(++depth) {}
        ~Nested() { --depth; }
    } nested{depth};
    const auto* widget = widget_table::find(node.kind);
    if (!widget) {
        if (const auto* component = component_of(node)) {
            const auto* stands = entries_of(*component);
            if (!stands) return invoke(node, *component, given_id);
            report("view_kind", node.span,
                   "'" + node.kind + "' stands for " + with_article(*stands) + "; write it " + place_of(*stands) + ".");
            return std::nullopt;
        }
        const auto& hidden = tree.hidden[modules.back()];
        std::string message;
        if (const auto reason = hidden.find(node.kind); reason != hidden.end())
            message = reason->second;
        else if (entry_kind(node.kind))
            message = "Write " + with_article(node.kind) + " " + place_of(node.kind) + ".";
        else {
            const auto kinds = view_widgets();
            message = "Use a component or";
            for (std::size_t i = 0; i < kinds.size(); ++i)
                message += (i == 0 ? " " : i + 1 == kinds.size() ? " or " : ", ") + std::string(kinds[i].kind);
            message += ", not '" + node.kind + "'.";
        }
        report("view_kind", node.span, std::move(message));
        return std::nullopt;
    }
    Props props;
    props.source = SourceLocation{file(), node.span};
    props.id = given_id;
    std::map<std::string, const Property*, std::less<>> own; // Kind-specific properties and events.
    std::set<std::string, std::less<>> seen;
    const Style* styled = nullptr;           // The style `style:` names, whose class follows `classes`.
    const Property* varied = nullptr;        // `variant:`, read once the style is known.
    std::optional<std::string> varied_class; // The class of the variant it chooses, after the style's.
    const auto* outer = std::exchange(together, &node.properties);
    for (const auto& property : node.properties) {
        const auto key = (property.event ? "on " : "") + property.name;
        if (!seen.insert(key).second) {
            report("view_property", property.span, "Set `" + key + "` once.");
            continue;
        }
        if (key == "key") continue; // keyed() checked it.
        if (key == "style") {
            styled = named_style(property);
            continue;
        }
        if (key == "variant") {
            varied = &property;
            continue;
        }
        if (!property.event && common(property, props)) continue;
        own[key] = &property;
    }
    together = outer;
    if (varied && !seen.contains("style"))
        report("view_property", varied->span,
               "`variant` chooses a variant of the style `style:` names; give the element `style:` too.");
    else if (varied && styled)
        if (auto chosen = variant_class(*varied, *styled)) varied_class = std::move(*chosen);
    if (styled) props.classes.push_back(tree.class_of(*styled));
    if (varied_class) props.classes.push_back(std::move(*varied_class));
    if (auto layouts = width_layouts(node.children)) props.style.width_layouts = std::move(*layouts);
    const auto child = std::find_if(node.children.begin(), node.children.end(),
                                    [](const Node& child) { return !is_width_layout(child); });
    if (widget->children == ViewChildren::none && child != node.children.end())
        report("view_property", child->span, node.kind + " holds no child elements.");
    Arguments arguments;
    for (const auto& descriptor : widget->properties) {
        auto& argument = arguments.items.emplace_back(Argument{&descriptor});
        const auto key = (descriptor.event ? "on " : "") + std::string(descriptor.name);
        if (const auto found = own.find(key); found != own.end()) {
            argument.property = found->second;
            own.erase(found);
        } else if (descriptor.required) {
            report("view_property", node.span, node.kind + " needs `" + key + "`.");
            arguments.valid = false;
        }
    }
    for (auto& argument : arguments.items)
        if (argument.property && (!convert(argument) || (argument.descriptor->name == "label" &&
                                                         !labelled(*argument.property, label_code(node.kind, false)))))
            arguments.valid = false;
    for (const auto& argument : arguments.items)
        if (const auto* on = std::get_if<bool>(&argument.value); on && argument.descriptor->name == "pointer_through")
            props.pointer_through = *on;
    const auto lower = lowerings[static_cast<std::size_t>(widget - widget_table::widgets)].lower;
    const auto* outer_children = std::exchange(element_children, &node.children);
    auto made = (this->*lower)(node, std::move(props), arguments, root);
    element_children = outer_children;
    for (const auto& [key, property] : own)
        report("view_property", property->span, node.kind + " has no `" + key + "`." + renamed(key));
    return made;
}

namespace {

// Loads a view's file and, through the host's sources, each file it imports, once each.
struct ImportLoader {
    const ViewSources& sources;
    detail::ViewTree& tree;
    std::vector<std::string> loading;                               // Files being loaded, outermost first.
    std::vector<std::vector<const Component*>> own;                 // Each loaded file's components.
    std::vector<std::vector<const Style*>> own_styles;              // Each loaded file's styles.
    std::vector<std::vector<const TokenDeclaration*>> own_tokens;   // Each loaded file's tokens.
    std::vector<std::vector<const RecordDeclaration*>> own_records; // Each loaded file's records.
    bool styles_only = false; // Loading a style module, whose files declare styles, tokens and themes alone.

    [[noreturn]] static void fail(const std::string& file, SourceSpan span, std::string message,
                                  const char* code = "view_import") {
        throw Failure{view_error(code, file, span, std::move(message))};
    }
    // Makes a component usable in a file under `name`, unless another component already is.
    void add(std::size_t module, const std::string& name, const Component& component, const std::string& file,
             SourceSpan span) {
        if (name != component.name && widget_table::find(name))
            fail(file, span,
                 "'" + name + "' is a widget kind; import component '" + component.name +
                     "' under another name with `as`.");
        const auto [found, added] = tree.visible[module].emplace(name, &component);
        if (!added && found->second != &component)
            fail(file, span,
                 "'" + name + "' names components of both " + tree.files[found->second->module] + " and " +
                     tree.files[component.module] + "; import one under another name: `import { " + component.name +
                     " as <Name> } from \"...\"`.");
        tree.hidden[module].erase(name);
    }
    // The components a loaded file exports: those it marks `export`, or all of them when it marks none.
    std::vector<const Component*> exports(std::size_t found) const {
        std::vector<const Component*> made;
        for (const auto* component : own[found])
            if (component->exported) made.push_back(component);
        return made.empty() ? own[found] : made;
    }
    static bool exported(const std::vector<const Component*>& exports, const Component* component) {
        return std::find(exports.begin(), exports.end(), component) != exports.end();
    }
    // The styles a loaded file shares: those it marks `export`, or all of them when it marks none.
    std::vector<const Style*> shared_styles(std::size_t found) const {
        std::vector<const Style*> made;
        for (const auto* style : own_styles[found])
            if (style->exported) made.push_back(style);
        return made.empty() ? own_styles[found] : made;
    }
    // Takes a shader, image, font or icon a file imports. Apart from load(), whose frame each import nests.
    void resource(const Import& import, const std::string& file, std::size_t module) {
        if (import.kind == Import::Kind::image) {
            const auto path = resource_path(import.path, file, "");
            const auto name = path ? std::string_view(*path).substr(path->rfind('/') + 1) : std::string_view();
            if (!path || name.find('.') == std::string_view::npos || name.ends_with(".kumihimo") ||
                name.ends_with(".slang"))
                fail(file, import.span,
                     "Import an image file, such as \"images/logo.png\", by a path relative to this file, with "
                     "`/` between folders, that stays within the root.");
            tree.images[module].emplace(import.alias, detail::ViewTree::ShaderImport{*path, import.span});
            if (std::find(tree.image_files.begin(), tree.image_files.end(), *path) == tree.image_files.end())
                tree.image_files.push_back(*path);
            return;
        }
        if (import.kind == Import::Kind::font) {
            std::optional<std::string> path;
            for (const auto extension : {".ttf", ".otf", ".ttc", ".otc"})
                if (!path) path = resource_path(import.path, file, extension);
            if (!path)
                fail(file, import.span,
                     "Import a font file, .ttf, .otf, .ttc or .otc, by a path relative to this file, with `/` "
                     "between folders, that stays within the root.");
            tree.fonts[module].emplace(import.alias, detail::ViewTree::ShaderImport{*path, import.span});
            if (std::find(tree.font_files.begin(), tree.font_files.end(), *path) == tree.font_files.end())
                tree.font_files.push_back(*path);
            return;
        }
        if (import.kind == Import::Kind::shader) {
            const auto path = resource_path(import.path, file, ".slang");
            if (!path)
                fail(file, import.span,
                     "Import a .slang shader by a path relative to this file, with `/` between folders, that "
                     "stays within the root.");
            tree.shaders[module].emplace(import.alias, detail::ViewTree::ShaderImport{*path, import.span});
            if (std::find(tree.shader_files.begin(), tree.shader_files.end(), *path) == tree.shader_files.end())
                tree.shader_files.push_back(*path);
            return;
        }
        if (import.kind == Import::Kind::icon) {
            const auto path = resource_path(import.path, file, ".svg");
            if (!path)
                fail(file, import.span,
                     "Import an .svg icon by a path relative to this file, with `/` between folders, that stays "
                     "within the root.");
            auto& svg = tree.icon_sources[*path];
            if (!svg) {
                auto text = sources ? sources(*path) : std::nullopt;
                if (!text)
                    fail(file, import.span,
                         sources ? "No source is named '" + *path + "'."
                                 : "Supply the view's sources to import '" + *path + "'.");
                if (text->size() > max_view_bytes)
                    fail(*path, {0, 0}, "Keep an icon's source within 1 MiB.", "view_size");
                const auto parsed = kumihimo::detail::cached_svg_image(*text);
                if (!*parsed) {
                    const auto& problem = parsed->diagnostics.front();
                    const auto at = std::min(problem.byte_offset.value_or(0), text->size());
                    fail(*path, {at, std::min(at + 1, text->size())}, problem.message, problem.code.c_str());
                }
                svg = std::make_shared<const std::string>(std::move(*text));
                tree.icon_files.push_back(*path);
            }
            tree.icons[module].emplace(import.alias, svg);
            return;
        }
    }
    // Parses a file, loads what it imports and returns its index among the view's files.
    std::size_t load(std::string_view source, const std::string& file, bool imported) {
        if (source.size() > max_view_bytes) fail(file, {0, 0}, "Keep a view source within 1 MiB.", "view_size");
        auto parsed = Parser(source, file).document(imported);
        if (styles_only)
            for (const auto& declaration : parsed.declarations) {
                using K = Declaration::Kind;
                if (declaration.kind != K::view && declaration.kind != K::component && declaration.kind != K::record)
                    continue;
                fail(file, declaration.span,
                     "A style module declares styles, tokens and themes, not " +
                         std::string(declaration.kind == K::view        ? "view"
                                     : declaration.kind == K::component ? "component"
                                                                        : "record") +
                         " '" + declaration.name + "'; keep it in another file.",
                     "view_styles");
            }
        const auto module = tree.files.size();
        tree.files.push_back(file);
        tree.visible.emplace_back();
        tree.hidden.emplace_back();
        tree.visible_styles.emplace_back();
        tree.hidden_styles.emplace_back();
        tree.shaders.emplace_back();
        tree.images.emplace_back();
        tree.fonts.emplace_back();
        tree.icons.emplace_back();
        own.emplace_back();
        own_styles.emplace_back();
        own_tokens.emplace_back();
        tree.visible_tokens.emplace_back();
        own_records.emplace_back();
        tree.visible_records.emplace_back();
        if (imported)
            for (const auto& declaration : parsed.declarations)
                if (declaration.kind == Declaration::Kind::view)
                    fail(file, declaration.span, "An imported file defines components, not a view.");
        loading.push_back(file);
        // The styles import lists name, and those imported files share, by the name this file uses. Its own come
        // first, then the listed ones; a name two files share is reported where an element uses it.
        std::map<std::string, const Style*, std::less<>> listed_styles, shared;
        for (const auto& import : parsed.imports) {
            if (import.kind != Import::Kind::view) {
                resource(import, file, module);
                continue;
            }
            const auto path = import_path(import.path, file);
            if (!path)
                fail(file, import.span,
                     "Import a .kumihimo file by a path relative to this file, with `/` between folders, that stays "
                     "within the root.");
            if (std::find(loading.begin(), loading.end(), *path) != loading.end())
                fail(file, import.span, "'" + *path + "' imports this file again: imports must not form a cycle.");
            std::size_t found = std::find(tree.files.begin(), tree.files.end(), *path) - tree.files.begin();
            if (found == tree.files.size()) {
                if (tree.files.size() >= max_view_files)
                    fail(file, import.span, "Load at most " + std::to_string(max_view_files) + " files for a view.",
                         "view_size");
                auto text = sources ? sources(*path) : std::nullopt;
                if (!text)
                    fail(file, import.span,
                         sources ? "No source is named '" + *path + "'."
                                 : "Supply the view's sources to import '" + *path + "'.");
                found = load(*text, *path, true);
            }
            const auto exported_here = exports(found);
            const auto shared_here = shared_styles(found);
            const auto hide = [&](const Component* component, std::string reason) {
                if (!tree.visible[module].contains(component->name))
                    tree.hidden[module].emplace(component->name, std::move(reason));
            };
            if (!import.selective) {
                for (const auto* component : own[found]) {
                    if (exported(exported_here, component))
                        add(module, component->name, *component, file, import.span);
                    else
                        hide(component, *path + " does not export component '" + component->name + "'.");
                }
            } else {
                for (const auto& name : import.names) {
                    const auto component = std::find_if(own[found].begin(), own[found].end(),
                                                        [&](const Component* c) { return c->name == name.name; });
                    const auto style = std::find_if(own_styles[found].begin(), own_styles[found].end(),
                                                    [&](const Style* s) { return s->name == name.name; });
                    if (component == own[found].end() && style == own_styles[found].end())
                        fail(file, name.span, *path + " defines no component or style '" + name.name + "'.");
                    // A name of both a component and a style imports each that the file exports.
                    const bool styled = style != own_styles[found].end() &&
                                        std::find(shared_here.begin(), shared_here.end(), *style) != shared_here.end();
                    if (styled) {
                        const auto [earlier, added] = listed_styles.emplace(name.alias, *style);
                        if (!added && earlier->second != *style)
                            fail(file, name.span,
                                 "'" + name.alias + "' names styles of both " + tree.files[earlier->second->module] +
                                     " and " + *path + "; import one under another name with `as`.");
                        if (component == own[found].end() || !exported(exported_here, *component)) continue;
                    } else if (component == own[found].end()) {
                        fail(file, name.span,
                             *path + " does not export style '" + name.name + "'; import one it marks `export style`.");
                    }
                    if (!exported(exported_here, *component))
                        fail(file, name.span,
                             *path + " does not export component '" + name.name +
                                 "'; import one it marks `export component`.");
                    add(module, name.alias, **component, file, name.span);
                }
                for (const auto* component : exported_here) {
                    const auto named = std::find_if(import.names.begin(), import.names.end(),
                                                    [&](const ImportedName& n) { return n.name == component->name; });
                    hide(component, named != import.names.end()
                                        ? "Component '" + component->name + "' of " + *path + " is imported as '" +
                                              named->alias + "' here."
                                        : "Component '" + component->name + "' of " + *path +
                                              " is not imported; name it in the import list: `import { " +
                                              component->name + " } from \"" + import.path + "\"`.");
                }
            }
            for (const auto* style : own_styles[found]) {
                if (std::find(shared_here.begin(), shared_here.end(), style) == shared_here.end()) {
                    tree.hidden_styles[module].emplace(style->name,
                                                       *path + " does not export style '" + style->name + "'.");
                    continue;
                }
                // A style a list imports under another name goes by that name.
                const auto renamed = std::find_if(import.names.begin(), import.names.end(), [&](const ImportedName& n) {
                    return n.name == style->name && n.alias != style->name;
                });
                if (renamed != import.names.end()) {
                    tree.hidden_styles[module].emplace(style->name, "Style '" + style->name + "' of " + *path +
                                                                        " is imported as '" + renamed->alias +
                                                                        "' here.");
                    continue;
                }
                const auto [earlier, added] = shared.emplace(style->name, style);
                if (!added && earlier->second && earlier->second != style) {
                    tree.hidden_styles[module].insert_or_assign(style->name,
                                                                "Both " + tree.files[earlier->second->module] +
                                                                    " and " + *path + " share a style '" + style->name +
                                                                    "'; import one under another name: `import { " +
                                                                    style->name + " as <Name> } from \"...\"`.");
                    earlier->second = nullptr;
                }
            }
            for (const auto* token : own_tokens[found]) tree.visible_tokens[module].emplace(token->name, token);
            for (const auto* record : own_records[found]) tree.visible_records[module].emplace(record->name, record);
        }
        for (auto& [name, component] : parsed.components) {
            component.module = module;
            const auto span = component.span;
            const auto& stored = tree.components.emplace_back(std::move(component));
            own[module].push_back(&stored);
            add(module, stored.name, stored, file, span);
        }
        // A style belongs to its file: another file's of the same name is another style.
        for (auto& style : parsed.styles) {
            if (listed_styles.contains(style.name))
                fail(file, {style.body.span.begin, style.body.span.begin + style.name.size()},
                     "Style '" + style.name +
                         "' is declared here and imported under the same name; import one under "
                         "another name with `as`.");
            style.module = module;
            const auto& stored = tree.styles.emplace_back(std::move(style));
            own_styles[module].push_back(&stored);
            tree.visible_styles[module].emplace(stored.name, &stored);
        }
        tree.visible_styles[module].insert(listed_styles.begin(), listed_styles.end());
        for (const auto& [name, style] : shared)
            if (style) tree.visible_styles[module].emplace(name, style);
        // A token names a theme variable the whole view shares.
        for (auto& token : parsed.tokens) {
            for (const auto& earlier : tree.tokens)
                if (earlier.name == token.name)
                    fail(file, token.name_span,
                         "Token '" + token.name + "' is declared in both " + tree.files[earlier.module] + " and " +
                             file + "; a token names a theme variable the whole view shares.");
            token.module = module;
            const auto& stored = tree.tokens.emplace_back(std::move(token));
            own_tokens[module].push_back(&stored);
            tree.visible_tokens[module].emplace(stored.name, &stored);
        }
        // A host chooses a theme by its name among all the files.
        for (auto& theme : parsed.themes) {
            for (const auto& earlier : tree.themes)
                if (earlier.name == theme.name)
                    fail(file, theme.name_span,
                         "Theme '" + theme.name + "' is declared in both " + tree.files[earlier.module] + " and " +
                             file + "; a host chooses a theme by its name.");
            theme.module = module;
            tree.theme_names.push_back(theme.name);
            tree.themes.push_back(std::move(theme));
        }
        // A record names a type the whole view shares.
        for (auto& record : parsed.records) {
            for (const auto& earlier : tree.records)
                if (earlier.name == record.name)
                    fail(file, record.name_span,
                         "Record '" + record.name + "' is declared in both " + tree.files[earlier.module] + " and " +
                             file + "; a record names a type the whole view shares.");
            record.module = module;
            const auto& stored = tree.records.emplace_back(std::move(record));
            own_records[module].push_back(&stored);
            tree.visible_records[module].emplace(stored.name, &stored);
        }
        loading.pop_back();
        // The interface and the props of components name records their file reaches.
        const auto known = [&](const std::string& name, SourceSpan span) {
            if (!tree.visible_records[module].contains(name))
                fail(file, span,
                     "No record is named '" + name + "'; declare `record " + name +
                         " { ... }` in this file or one it imports.",
                     "view_name");
        };
        for (const auto& component : tree.components) {
            if (component.module != module) continue;
            const auto check = [&](const std::vector<Prop>& props) {
                for (const auto& prop : props)
                    if (!prop.record.empty()) known(prop.record, prop.record_span);
            };
            check(component.props);
            for (const auto& slot : component.slots) check(slot.props);
        }
        if (!imported) {
            const std::function<void(const TypeName&)> visit = [&](const TypeName& type) {
                if (type.kind == TypeName::Kind::record) known(type.record, type.span);
                for (const auto& item : type.item) visit(item);
            };
            for (const auto& requirement : parsed.interface) {
                if (!requirement.record.empty()) known(requirement.record, requirement.record_span);
                if (requirement.parameters)
                    for (const auto& parameter : *requirement.parameters) visit(parameter.type);
            }
            tree.name = std::move(parsed.name);
            tree.interface = std::move(parsed.interface);
            tree.root = std::move(parsed.root);
        }
        return module;
    }
};

} // namespace

std::optional<std::string> import_path(std::string_view path, std::string_view from) {
    return resource_path(path, from, ".kumihimo");
}

namespace {
// Finds the bare names `anchor` and `target` take as author IDs although the view's interface declares a string of
// that name and no element of its files has such an ID, so that the author most likely meant to read the string.
struct ElementNames {
    struct Use {
        const Property* property;
        std::size_t module;
    };
    std::set<std::string, std::less<>> strings; // The string inputs and bindings the interface declares.
    std::set<std::string, std::less<>> ids;     // The IDs elements and component invocations write out.
    std::vector<Use> uses;                      // What names an element by one of `strings`.
    std::vector<std::string_view> locals;       // Props, states, loop items and slot props, which a bare name reads.

    void visit(const Node& node, std::size_t module) {
        const auto outer = locals.size();
        if (node.shape == Node::Shape::loop) locals.push_back(node.variable);
        for (const auto& [name, span] : node.taken) locals.push_back(name);
        if (node.shape == Node::Shape::element) {
            const auto* widget = widget_table::find(node.kind);
            for (const auto& property : node.properties) {
                const auto& written = property.value;
                const bool bare =
                    written.form == Written::Form::name && std::ranges::find(locals, written.text) == locals.end();
                if (property.event) continue;
                if (property.name == "id") {
                    if (bare || written.form == Written::Form::string) ids.insert(written.text);
                } else if (bare && widget && (property.name == "anchor" || property.name == "target") &&
                           strings.contains(written.text) &&
                           std::ranges::any_of(widget->properties, [&](const ViewPropertyDescriptor& descriptor) {
                               return descriptor.name == property.name && descriptor.type == ViewValueType::identifier;
                           })) {
                    uses.push_back({&property, module});
                }
            }
        }
        for (const auto& child : node.children) visit(child, module);
        for (const auto& arm : node.arms)
            for (const auto& child : arm) visit(child, module);
        locals.resize(outer);
    }
    static std::vector<Diagnostic> warnings(const detail::ViewTree& tree) {
        ElementNames names;
        for (const auto& requirement : tree.interface)
            if (requirement.type == Requirement::Type::string) names.strings.insert(requirement.name);
        if (names.strings.empty()) return {};
        names.visit(tree.root, 0);
        for (const auto& component : tree.components) {
            names.locals.clear();
            for (const auto& prop : component.props) names.locals.push_back(prop.name);
            for (const auto& state : component.states) names.locals.push_back(state.name);
            names.visit(component.root, component.module);
            for (const auto& entry : component.more) names.visit(entry, component.module);
        }
        std::vector<Diagnostic> found;
        for (const auto& [property, module] : names.uses) {
            const auto& written = property->value;
            if (names.ids.contains(written.text)) continue;
            auto warning = view_error("element_name", tree.files[module], written.span,
                                      "`" + property->name + "` takes the bare name '" + written.text +
                                          "' as an element's ID, which no element of the view has; write `(" +
                                          written.text + ")` to read the string of that name, or `\"" + written.text +
                                          "\"` for the ID of an element the host composes.");
            warning.severity = Severity::warning;
            found.push_back(std::move(warning));
        }
        return found;
    }
};
} // namespace

Result<LoadedView> LoadedView::parse(std::string_view source, std::string file, const ViewSources& sources) {
    auto tree = std::make_shared<detail::ViewTree>();
    try {
        ImportLoader{sources, *tree, {}, {}, {}, {}, {}}.load(source, file, false);
    } catch (const Failure& failure) {
        return {std::nullopt, {failure.diagnostic}};
    }
    tree->warnings = ElementNames::warnings(*tree);
    auto warnings = tree->warnings;
    return {LoadedView(std::move(tree)), std::move(warnings)};
}

const std::string& LoadedView::name() const noexcept { return tree_->name; }
const std::string& LoadedView::file() const noexcept { return tree_->files.front(); }
const std::vector<std::string>& LoadedView::files() const noexcept { return tree_->files; }
const std::vector<std::string>& LoadedView::shader_files() const noexcept { return tree_->shader_files; }
const std::vector<std::string>& LoadedView::image_files() const noexcept { return tree_->image_files; }
const std::vector<std::string>& LoadedView::font_files() const noexcept { return tree_->font_files; }
const std::vector<std::string>& LoadedView::icon_files() const noexcept { return tree_->icon_files; }
bool LoadedView::declares_interface() const noexcept { return !tree_->interface.empty(); }

Result<Element> LoadedView::compose(const ViewScope& fallback) const { return compose(fallback, nullptr, nullptr); }
Result<Element> LoadedView::compose(const ViewScope& fallback, const Scope& instance) const {
    return compose(fallback, nullptr, &instance);
}

Result<Element> detail::compose_presented(const LoadedView& view, const ViewScope& fallback, ViewMemo& memo,
                                          const Scope& instances) {
    return view.compose(fallback, &memo, &instances);
}

Result<Element> LoadedView::compose(const ViewScope& fallback, detail::ViewMemo* memo, const Scope* instance) const {
    detail::ViewLoader loader{scope_, fallback, *tree_};
    loader.instances = instance;
    if (instance && !instance->path().empty()) loader.owners.push_back(instance->path());
    loader.presented_only = memo != nullptr;
    loader.memo = memo;
    if (memo) memo->begin(scope_, fallback);
    // A host that does not supply what the view's interface declares is rejected before anything is composed.
    loader.check_interface();
    if (!loader.errors.empty()) return {std::nullopt, std::move(loader.errors)};
    auto element = loader.element(tree_->root, true);
    auto rules = loader.styles();
    if (!loader.lists.empty()) {
        loader.modules = {loader.list_owner->first};
        loader.report("view_property", loader.list_owner->second,
                      "A ComboBox's list, a ColorPicker's panel or a MenuBar's menus are composed beside it, which "
                      "needs a container: make the view's root a Column, Row or ScrollView.");
    }
    if (!loader.errors.empty()) return {std::nullopt, std::move(loader.errors)};
    // The runtime resolves a mounted view with the styles it took from the view itself.
    if (!memo) *element = detail::styled_element(std::move(*element), {std::move(rules)});
    return {std::move(*element), {}};
}

Result<StyleSheet> LoadedView::sheet(const ViewScope& fallback) const {
    detail::ViewLoader loader{scope_, fallback, *tree_};
    auto rules = loader.styles();
    if (!loader.errors.empty()) return {std::nullopt, std::move(loader.errors)};
    return {StyleSheet{std::move(rules)}, {}};
}

namespace {
// The theme of this name among the loaded files.
Result<Theme> make_theme(const detail::ViewTree& tree, std::string_view name, const ViewScope& own,
                         const ViewScope& fallback) {
    const auto found = std::find_if(tree.themes.begin(), tree.themes.end(),
                                    [&](const ThemeDeclaration& theme) { return theme.name == name; });
    if (found == tree.themes.end())
        return {std::nullopt,
                {{"view_name",
                  Severity::error,
                  {},
                  "No theme named '" + std::string(name) + "' is declared in " + tree.files.front() +
                      " or a file it imports."}}};
    detail::ViewLoader loader{own, fallback, tree};
    loader.tokens();
    auto made = loader.theme(*found);
    if (!loader.errors.empty()) return {std::nullopt, std::move(loader.errors)};
    return {std::move(made), {}};
}
} // namespace

const std::vector<std::string>& LoadedView::themes() const noexcept { return tree_->theme_names; }
Result<Theme> LoadedView::theme(std::string_view name, const ViewScope& fallback) const {
    return make_theme(*tree_, name, scope_, fallback);
}
const std::vector<std::string>& LoadedStyles::themes() const noexcept { return tree_->theme_names; }
Result<Theme> LoadedStyles::theme(std::string_view name, const ViewScope& scope) const {
    return make_theme(*tree_, name, scope, scope);
}

Result<LoadedStyles> LoadedStyles::parse(std::string_view source, std::string file, const ViewSources& sources) {
    auto tree = std::make_shared<detail::ViewTree>();
    try {
        ImportLoader{sources, *tree, {}, {}, {}, {}, {}, true}.load(source, file, true);
    } catch (const Failure& failure) {
        return {std::nullopt, {failure.diagnostic}};
    }
    return {LoadedStyles(std::move(tree)), {}};
}

Result<std::string> LoadedView::style_class(std::string_view style, std::string_view variant) const {
    return tree_->style_class(style, variant);
}
Result<std::string> LoadedStyles::style_class(std::string_view style, std::string_view variant) const {
    return tree_->style_class(style, variant);
}

const std::string& LoadedStyles::file() const noexcept { return tree_->files.front(); }
const std::vector<std::string>& LoadedStyles::files() const noexcept { return tree_->files; }
const std::vector<std::string>& LoadedStyles::shader_files() const noexcept { return tree_->shader_files; }
const std::vector<std::string>& LoadedStyles::image_files() const noexcept { return tree_->image_files; }
const std::vector<std::string>& LoadedStyles::font_files() const noexcept { return tree_->font_files; }
const std::vector<std::string>& LoadedStyles::icon_files() const noexcept { return tree_->icon_files; }

Result<StyleSheet> LoadedStyles::sheet(const ViewScope& scope) const {
    detail::ViewLoader loader{scope, scope, *tree_};
    auto rules = loader.styles();
    if (!loader.errors.empty()) return {std::nullopt, std::move(loader.errors)};
    return {StyleSheet{std::move(rules)}, {}};
}

std::vector<Diagnostic> check_styles(const LoadedStyles& styles, const ViewShaders& shaders,
                                     const ViewShapedFills& shaped_fills) {
    ViewScope scope;
    if (shaders) scope.shaders(shaders);
    if (shaped_fills) scope.shaped_fills(shaped_fills);
    detail::ViewLoader loader{scope, scope, *styles.tree_};
    loader.checking = true;
    (void)loader.styles();
    loader.themes();
    return std::move(loader.errors);
}

namespace {
// Whether a command ID, or a family's prefix, has the form the command registry accepts: dot-separated
// `[a-z][a-z0-9_]*` segments, at least two in an ID, within 128 bytes.
bool command_id(std::string_view id, bool prefix) {
    if (id.empty() || id.size() > 128) return false;
    std::size_t segments = 0;
    for (std::size_t at = 0; at <= id.size();) {
        const auto dot = std::min(id.find('.', at), id.size());
        const auto segment = id.substr(at, dot - at);
        if (segment.empty() || segment.front() < 'a' || segment.front() > 'z') return false;
        for (const char c : segment)
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
        ++segments;
        at = dot + 1;
    }
    return prefix || segments >= 2;
}
} // namespace

std::vector<Diagnostic> check_view(const LoadedView& view, const ViewShaders& shaders,
                                   const ViewShapedFills& shaped_fills) {
    const auto& tree = *view.tree_;
    if (tree.interface.empty()) return {};
    // Host data of a C++ type the checker cannot know, which the widget reading it leaves unchecked.
    struct Unknown {
        bool operator==(const Unknown&) const = default;
    };
    PlaceholderTextShaper text;
    Runtime probe({.viewport = {640, 480}, .text = &text});
    ViewScope scope;
    if (shaders) scope.shaders(shaders);
    if (shaped_fills) scope.shaped_fills(shaped_fills);
    std::vector<Diagnostic> errors;
    using K = Requirement::Kind;
    using T = Requirement::Type;
    for (const auto& requirement : tree.interface) {
        const auto& name = requirement.name;
        if (requirement.kind == K::command) {
            if (!command_id(name, requirement.family)) {
                errors.push_back(view_error("view_interface", tree.files.front(), requirement.span,
                                            "'" + name + (requirement.family ? ".*" : "") +
                                                "' is not a command ID: use at least two dot-separated lower-case "
                                                "identifier segments, within 128 bytes."));
                continue;
            }
            if (requirement.family) continue;
            // A command declared with parameters takes them, so the view's requests are checked against them.
            Command made(name, name);
            if (requirement.parameters)
                for (const auto& parameter : *requirement.parameters)
                    made.parameter(detail::ViewLoader::parameter_of(tree, parameter.name, parameter.type));
            if (auto handle = probe.command(std::move(made))) scope.command(*handle.value);
            continue;
        }
        try {
            switch (requirement.type) {
                case T::string:
                    if (requirement.kind == K::binding)
                        scope.state(name, probe.state(name, std::string()));
                    else
                        scope.value(name, Value<std::string>(std::string()));
                    break;
                case T::boolean:
                    scope.state(name, probe.state(name, false));
                    break;
                case T::integer:
                    scope.state(name, probe.state(name, 0));
                    break;
                case T::decimal:
                case T::number:
                    scope.state(name, probe.state(name, 0.0f));
                    break;
                case T::real:
                    scope.state(name, probe.state(name, 0.0));
                    break;
                case T::text_edit:
                    if (auto edit = make_text_edit_state(1, "")) scope.state(name, probe.state(name, *edit.value));
                    break;
                case T::color:
                    scope.state(name, probe.state(name, HsvColor{}));
                    break;
                case T::widths:
                    scope.state(name, probe.state(name, ColumnWidths{}));
                    break;
                case T::strings:
                    scope.list(name, Value<std::vector<std::string>>(std::vector<std::string>{"item"}));
                    break;
                case T::records: {
                    // A typed list's record has each field it declares, so the view's reads of them are checked.
                    ViewRecord made;
                    if (const auto* record = requirement.record.empty() ? nullptr : tree.record(requirement.record))
                        for (const auto& field : record->fields) {
                            using N = TypeName::Kind;
                            const auto kind =
                                field.type.kind == N::optional ? field.type.item.front().kind : field.type.kind;
                            made.emplace(field.name, kind == N::number    ? ViewField(0.0)
                                                     : kind == N::boolean ? ViewField(false)
                                                                          : ViewField(std::string()));
                        }
                    scope.list(name, Value<std::vector<ViewRecord>>(std::vector<ViewRecord>{std::move(made)}));
                    break;
                }
                case T::data:
                case T::command:
                    scope.data(name, Value<Unknown>(Unknown{}));
                    break;
                case T::image:
                    scope.data(name, Value<ImageHandle>(ImageHandle{}));
                    break;
                case T::font:
                    scope.font(name, FontId{});
                    break;
                case T::element:
                    scope.element(name, [] { return Box({}); });
                    break;
            }
        } catch (const ReactiveError& error) {
            auto diagnostic = error.diagnostic();
            diagnostic.byte_offset = requirement.span.begin;
            diagnostic.source = DiagnosticSource{{tree.files.front(), requirement.span}, DiagnosticOrigin::value};
            errors.push_back(std::move(diagnostic));
        }
    }
    if (!errors.empty()) return errors;
    detail::ViewLoader loader{scope, scope, tree};
    loader.checking = true;
    ReactiveRuntime reactive;
    detail::LocalStates states(
        reactive, [](std::string text, TextLines lines) { return make_text_edit_state(1, std::move(text), lines); });
    const auto instances = states.root();
    loader.instances = &instances;
    loader.check_interface();
    (void)loader.element(tree.root, true);
    (void)loader.styles();
    loader.themes();
    if (!loader.lists.empty()) {
        loader.modules = {loader.list_owner->first};
        loader.report("view_property", loader.list_owner->second,
                      "A ComboBox's list, a ColorPicker's panel or a MenuBar's menus are composed beside it, which "
                      "needs a container: make the view's root a Column, Row or ScrollView.");
    }
    // A component composed several times reports a problem of its body once.
    std::vector<Diagnostic> unique = tree.warnings;
    for (auto& diagnostic : loader.errors) {
        const auto same = [&](const Diagnostic& earlier) {
            return earlier.code == diagnostic.code && earlier.message == diagnostic.message &&
                   earlier.byte_offset == diagnostic.byte_offset && earlier.source == diagnostic.source;
        };
        if (std::none_of(unique.begin(), unique.end(), same)) unique.push_back(std::move(diagnostic));
    }
    return unique;
}

Result<Element> load_view(std::string_view source, std::string file, const ViewScope& scope,
                          const ViewSources& sources) {
    auto view = LoadedView::parse(source, std::move(file), sources);
    if (!view) return {std::nullopt, std::move(view.diagnostics)};
    auto element = view.value->compose(scope);
    element.diagnostics.insert(element.diagnostics.end(), view.diagnostics.begin(), view.diagnostics.end());
    return element;
}

} // namespace kumihimo::authoring
