#include <kumihimo/input/text_history.hpp>
#include <kumihimo/text/text_boundary.hpp>
#include "../check.hpp"
#include <iostream>
#include <stdexcept>
#include <utility>

using namespace kumihimo;
using kumihimo::test::check;

namespace {
template<class T> T take(Result<T> result) {
    check(static_cast<bool>(result), "An edit was rejected");
    return std::move(*result.value);
}
// A field whose every edit is accepted and reported.
struct Field {
    TextEditState state = take(make_text_edit_state(1, "", TextLines::multiple));
    TextHistory history;
    void edit(decltype(TextEditRequest::operation) operation, TextChange change = TextChange::separate) {
        const auto before = state;
        state = take(edit_text(state, {state.owner, state.revision, std::move(operation)}));
        history.record(before, state, change);
    }
    void type(std::string_view text) {
        for (std::size_t at = 0; at < text.size();) {
            const auto next = text_grapheme_right(text, at);
            edit(TextEditInsert{std::string(text.substr(at, next - at))}, TextChange::typed);
            at = next;
        }
    }
    void backspace() { edit(TextEditErase{}, TextChange::erased_backward); }
    bool undo() {
        auto next = history.undo(state);
        if (!next) return false;
        check(next->revision == state.revision + 1 && validate(*next).empty(), "Undo must give a valid new revision");
        state = std::move(*next);
        history.undone();
        return true;
    }
    bool redo() {
        auto next = history.redo(state);
        if (!next) return false;
        check(next->revision == state.revision + 1 && validate(*next).empty(), "Redo must give a valid new revision");
        state = std::move(*next);
        history.redone();
        return true;
    }
    bool is(std::string_view text, std::size_t anchor, std::size_t caret) const {
        return state.text == text && state.anchor == anchor && state.caret == caret;
    }
};

void steps() {
    Field field;
    check(!field.undo() && !field.redo(), "A new field must have no steps");
    field.type("one two\nthree");
    check(field.undo() && field.is("one two\n", 8, 8) && field.undo() && field.is("one ", 4, 4) && field.undo() &&
              field.is("", 0, 0) && !field.undo(),
          "Typing must come apart where words begin");
    check(field.redo() && field.is("one ", 4, 4) && field.redo() && field.redo() &&
              field.is("one two\nthree", 13, 13) && !field.redo(),
          "Redo must return every step");

    // A run of Backspace is one step; a move between two edits makes two.
    for (int i = 0; i < 3; ++i) field.backspace();
    field.edit(TextEditMove{TextMove::left});
    field.edit(TextEditMove{TextMove::right});
    field.backspace();
    check(field.undo() && field.is("one two\nth", 10, 10) && field.undo() && field.is("one two\nthree", 13, 13),
          "A caret move must end a step");

    // A replaced selection returns selected, and typing goes on in its step; a new step drops the redo steps.
    field.edit(TextEditSelection{7, 4});
    field.type("six");
    check(!field.redo() && field.undo() && field.is("one two\nthree", 7, 4) && field.redo() &&
              field.is("one six\nthree", 7, 7),
          "A replaced selection must return with its direction");
    field.type("!");
    check(field.undo() && field.is("one six\nthree", 7, 7), "Typing after a redo must be a step of its own");

    // A paste stands alone between typed text.
    field.type("a");
    field.edit(TextEditInsert{"bc"});
    field.type("d");
    check(field.undo() && field.undo() && field.is("one sixa\nthree", 8, 8), "A paste must be a step of its own");
}

void composition() {
    Field field;
    field.type("a");
    const std::string nihon = "\xe6\x97\xa5\xe6\x9c\xac";
    field.edit(TextCompositionStart{});
    const auto id = field.state.composition->id;
    field.edit(TextCompositionUpdate{id, nihon, 3});
    check(!field.history.undo(field.state), "An open composition must offer no step");
    field.edit(TextCompositionCommit{id, nihon});
    check(field.undo() && field.is("a", 1, 1) && field.redo() && field.is("a" + nihon, 7, 7),
          "A commit must be one step, without its preedit");
    // Two characters that share their first bytes: the step keeps whole ones.
    field.edit(TextEditSelection{1, 4});
    field.edit(TextEditInsert{"\xe6\x97\xa6"});
    check(field.undo() && field.is("a" + nihon, 1, 4) && field.redo(), "A step must keep whole characters");
    // The ideographic space parts words too.
    field.edit(TextEditSelection{field.state.text.size(), field.state.text.size()});
    const auto before = field.state.text;
    field.type("x\xe3\x80\x80y");
    check(field.undo() && field.state.text == before + "x\xe3\x80\x80", "An ideographic space must end a word");
}

void limits() {
    Field field;
    field.type("ab");
    // A text that changed without a report, another owner and a rejected step.
    auto other = field.state;
    other.text = "host";
    check(!field.history.undo(other), "A replaced text must offer no step");
    other = field.state;
    other.owner = 2;
    check(!field.history.undo(other), "Another owner must offer no step");
    check(field.history.undo(field.state) && field.history.undo(field.state), "A rejected step must stay");
    // Recording after such a change starts again from the new text.
    field.state.text = "host";
    field.state.anchor = field.state.caret = 4;
    ++field.state.revision;
    field.type("!");
    check(field.undo() && field.is("host", 4, 4) && !field.undo(), "Steps must not reach back over a replaced text");
    field.history.clear();
    check(!field.redo(), "Clear must drop every step");

    Field many;
    for (std::size_t i = 0; i < TextHistory::max_steps + 5; ++i) many.edit(TextEditInsert{"x"});
    std::size_t undone = 0;
    while (many.undo()) ++undone;
    check(undone == TextHistory::max_steps && many.state.text == "xxxxx", "The oldest steps must leave first");
}
} // namespace

int main() {
    try {
        steps();
        composition();
        limits();
        std::cout << "Text history step, selection, composition and limit checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
