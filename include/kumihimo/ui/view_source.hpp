#pragma once

#include <kumihimo/ui/authoring.hpp>
#include <map>
#include <memory>
#include <variant>

namespace kumihimo::authoring {

namespace detail {
struct ViewLoader;
struct ViewTree;
} // namespace detail

// The names a `.kumihimo` view refers to, which the host supplies: values a property reads, states a control binds
// and commands a control requests. A view reaches nothing else, so every name it uses is checked, with its type,
// when it is composed. A later entry under a name replaces an earlier one of the same kind.
class ViewScope final {
public:
    // A text a property such as a Text's `text` or a control's `label` reads, such as a computed summary.
    ViewScope& value(std::string name, Value<std::string> value) {
        values_.insert_or_assign(std::move(name), std::move(value));
        return *this;
    }
    // A state a control binds with `bind(name)`. A string state can also be read where a text is expected.
    template<BindableState T> ViewScope& state(std::string name, Signal<T> state) {
        states_.insert_or_assign(std::move(name), State(std::move(state)));
        return *this;
    }
    // A registered command, which `on activate: <command ID>` requests.
    ViewScope& command(const CommandHandle& command) { return this->command(command.id(), command); }
    // A registered command under a name of the view's own, which `on activate: <name>` requests.
    ViewScope& command(std::string name, const CommandHandle& command) {
        commands_.insert_or_assign(std::move(name), command);
        return *this;
    }
    // Whether the scope holds anything under this name.
    bool contains(std::string_view name) const {
        return values_.contains(name) || states_.contains(name) || commands_.contains(name);
    }

private:
    using State = std::variant<Signal<bool>, Signal<TextEditState>, Signal<int>, Signal<float>, Signal<std::string>>;
    std::map<std::string, Value<std::string>, std::less<>> values_;
    std::map<std::string, State, std::less<>> states_;
    std::map<std::string, CommandHandle, std::less<>> commands_;
    friend struct detail::ViewLoader;
};

// Parses a `.kumihimo` source holding one `view <Name> { <element> }` and composes its element as the C++ form
// functions would, each node located at its span in `file`, so a later rejection such as a Checkbox without an ID
// names the source's byte range. The source is at most 1 MiB of UTF-8, nested at most max_document_depth deep.
// Elements are Column, Row and ScrollView, which hold child elements, Text, Button, Checkbox, TextInput, Slider,
// Tabs of Tab entries, Dropdown and ComboBox of Option entries, and Horizontal and VerticalSplitPane of two panes, as
// docs/architecture/ui-model.md lists their properties; every element takes `id`, `classes`, `padding`, `gap`,
// `width`, `height`, `grow`, `background`, `color` and `font_size`. A property reads one or more strings, numbers, a
// #RRGGBB[AA], rgb(r, g, b) or rgba(r, g, b, a) color, a name from the scope or `bind(<state>)`. Problems are reported with the source span: view_syntax,
// view_kind, view_property, view_value and view_name, and view_size or view_depth past the bounds.
Result<Element> load_view(std::string_view source, std::string file, const ViewScope& scope);

// A parsed `.kumihimo` view whose names are bound when it is composed, which Runtime::load_view returns. bind(),
// value() and command() bind the view's names; a name bound here hides anything the fallback scope holds under it,
// whatever its kind, so the host can bind a view to other states and commands than the runtime's own. Copies share
// the parsed source and keep their own bindings.
class LoadedView final {
public:
    // Parses the source as load_view does, reporting view_size, view_depth and view_syntax; names are not resolved.
    static Result<LoadedView> parse(std::string_view source, std::string file);

    const std::string& name() const noexcept; // The name after `view`.
    const std::string& file() const noexcept;
    template<BindableState T> LoadedView& bind(std::string name, Signal<T> state) {
        scope_.state(std::move(name), std::move(state));
        return *this;
    }
    LoadedView& value(std::string name, Value<std::string> value) {
        scope_.value(std::move(name), std::move(value));
        return *this;
    }
    // `on activate: <name>` requests this command. A name the view does not bind is a command ID the fallback holds.
    LoadedView& command(std::string name, const CommandHandle& command) {
        scope_.command(std::move(name), command);
        return *this;
    }
    // Composes the view as load_view does: each name resolves first to what this view binds, then to the
    // fallback's entry of that name, checked with its type. Reports view_kind, view_property, view_value and
    // view_name.
    Result<Element> compose(const ViewScope& fallback = {}) const;

private:
    explicit LoadedView(std::shared_ptr<const detail::ViewTree> tree) : tree_(std::move(tree)) {}
    std::shared_ptr<const detail::ViewTree> tree_;
    ViewScope scope_;
};

} // namespace kumihimo::authoring
