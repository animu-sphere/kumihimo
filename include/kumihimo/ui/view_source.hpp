#pragma once

#include <kumihimo/ui/authoring.hpp>
#include <map>
#include <variant>

namespace kumihimo::authoring {

namespace detail {
struct ViewLoader;
}

// The names a `.kumihimo` view refers to, which the host supplies: values a property reads, states a control binds
// and commands a control requests. A view reaches nothing else, so every name it uses is checked, with its type,
// when it is loaded. A later entry under a name replaces an earlier one of the same kind.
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
    ViewScope& command(const CommandHandle& command) {
        commands_.insert_or_assign(command.id(), command);
        return *this;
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
// Elements are Column and Row, which hold child elements, Text (`text`), Button (`label` and `on activate`) and
// Checkbox (`label` and `checked: bind(<state>)`); every element takes `id`, `padding`, `gap`, `width`, `height`,
// `grow`, `background`, `color` and `font_size`. A property reads a string, numbers, a #RRGGBB[AA], rgb(r, g, b) or
// rgba(r, g, b, a) color, or a name from the scope. Problems are reported with the source span: view_syntax,
// view_kind, view_property, view_value and view_name, and view_size or view_depth past the bounds.
Result<Element> load_view(std::string_view source, std::string file, const ViewScope& scope);

} // namespace kumihimo::authoring
