#pragma once

#include <kumihimo/input/text_edit.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kumihimo {

// How an accepted edit changed the text, which decides what it is undone with.
enum class TextChange : std::uint8_t {
    typed,           // A character or a line break from the keyboard.
    erased_backward, // One character before the caret, without a selection.
    erased_forward,  // One character after it.
    separate,        // Anything else, such as a paste, a cut, a committed composition or an erased word or selection.
};

// The undo and redo steps of one editing lifetime. The host owns it, reports each accepted edit and requests what
// undo() and redo() return through the field's command like any other edit. It calls nothing and holds no state of
// the field: once the text changes without a report, as when the host loads another value, its steps no longer fit
// and it offers none.
//
// Typing joins one step until a new word begins after white space, and so does a run of Backspace or of Delete. A caret
// move, an undo or any other change of the field's revision between two edits ends the step.
class TextHistory final {
public:
    static constexpr std::size_t max_steps = 200; // The oldest leave first.

    // The accepted states around an edit. An edit that leaves the text alone, such as a caret move, adds nothing. A new
    // step discards those that could be redone.
    void record(const TextEditState& before, const TextEditState& after, TextChange change = TextChange::separate);
    // The state one step back or forward, as a new revision with the text and the selection it had; none without such
    // a step, for another owner, for a text that changed without a report or while a composition is open.
    std::optional<TextEditState> undo(const TextEditState&) const;
    std::optional<TextEditState> redo(const TextEditState&) const;
    // Call once the state that undo() or redo() returned is accepted. A rejected one keeps the step where it was.
    void undone();
    void redone();
    void clear();

private:
    struct Step {
        std::size_t at = 0;
        std::string removed, inserted;
        std::size_t anchor = 0, caret = 0;             // The selection before it.
        std::size_t after_anchor = 0, after_caret = 0; // And after it.
    };
    bool fits(const TextEditState&) const;
    std::uint64_t owner_ = 0;
    std::string text_; // The accepted text at cursor_.
    std::vector<Step> steps_;
    std::size_t cursor_ = 0; // Steps before it are done.
    // The revision the last step left, and its change, while an edit can still join it.
    std::uint64_t open_ = 0;
    TextChange change_ = TextChange::separate;
};

} // namespace kumihimo
