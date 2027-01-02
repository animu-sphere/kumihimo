# TextEditor

`authoring::TextEditor` presents a host-owned multiple-line `TextEditState` as a labelled editor. Its text may contain LF line breaks, wraps to the field width and grows with its rows, up to a [height you give](#limit-its-height). The [Inspector](inspector-hierarchy.md#notes-text-editor) uses one for each item's Notes.

## Compose an editor

```cpp
namespace ui = kumihimo::authoring;
auto notes = take(make_text_edit_state(owner, "First line\nSecond", TextLines::multiple));
auto editor = ui::TextEditor("Notes", notes, "item.notes", {.node = {.id = "notes"}});
```

The editor takes the same label, `Value<TextEditState>` and `TextEditorProps::disabled` as a [TextInput](text-number-input.md), and the same stable nonempty ID requirement (`text_editor_id`). It generates the same parts: a Column of `<id>-label`, an `<id>-field` Row holding `<id>-value` (the presented text), whose [look](text-number-input.md#restyle-its-parts) starts the lines at the top, and an unnamed `Selection <anchor>:<caret>` Text, which reads `Composition <begin>:<end> caret <caret>` during composition.

The state must be created with `TextLines::multiple`. Lowering rejects a single-line state at the value Text's `text` property with `edit_lines`, and TextInput and NumberInput reject a multiple-line state the same way. Other malformed observations fail with the [logical editor's](../architecture/input.md#implemented-logical-string-editing) diagnostics, such as `carriage_return`.

## Limit its height

```cpp
auto editor = ui::TextEditor("Notes", notes, "item.notes", {.node = {.id = "notes"}, .max_field_height = 160.f});
```

`max_field_height` is the most the `<id>-field` part grows to, in logical units with its border and padding. Longer text scrolls inside the field, a scroll box under that ID, and the label stays in place. Zero, a negative or a non-finite height is rejected with `text_editor_height`. Without it the field shows every row, and the page around it scrolls.

On the runtime facade, either kind of editor keeps its caret in sight:

- Typing, moving the caret, a preedit and focus from the keyboard scroll the field, and then the boxes around it, as little as it takes to show the caret. An editor that fits its page is still shown whole. A wheel looks elsewhere until the next of these.
- A selection dragged above or below the field takes the last row in sight and goes on while the pointer is held there. The field scrolls on the time `advance()` is given, ten units a second for each unit of distance, from 40 up to 1200. Once the field is at its end, or when it does not scroll, the page around it scrolls. `transitioning()` is true meanwhile, so a host that already advances while it is true needs no change; `scrolls_selection()` answers for this alone.
- It starts only when the pointer leaves the box, so in a window without room around the box, such as a maximized one, a pointer at the screen's edge does not scroll. Columns do not scroll sideways, as rows wrap.

A host without the runtime routes the wheel with [`route_scroll`](../architecture/input.md#implemented-scroll-routing) and shows the caret with `scroll_into_view(input, value, caret)`, given the `<id>-value` node and the rectangle from its [caret layout](#caret-geometry).

## Line breaks and limits

A multiple-line buffer accepts LF only. Insertions, preedit and commit text containing CR fail with `carriage_return`; hosts normalize CRLF and lone CR to LF before submitting text, for example on paste. The 4096-byte UTF-8 limit covers the whole buffer, including its line breaks. Selection and caret offsets stay UTF-8 bytes at scalar boundaries, and an LF is one ordinary byte: Backspace at a line start joins the lines.

Home and End in a `TextEditMove` still address the buffer ends. Row-aware movement is geometric: the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) routes it, and a host without the runtime maps it as below.

## Words

`TextMove::word_left`/`word_right` move the caret by word, keeping the anchor when `extend` is set, and `TextErase::word_backward`/`word_forward` erase the bytes the same move would cross when the selection is empty; a nonempty selection is erased like any other. Each is a logical operation on the buffer, so TextInput and NumberInput drafts accept them too. `text_word_left` and `text_word_right` return the reached offsets.

Arrow keys, Backspace and Delete take one [grapheme cluster](../architecture/text.md#implemented-grapheme-clusters) at a time, so a letter with its combining marks or an emoji sequence is one step. Words also hold whole clusters. They are those of the [Unicode word boundaries](../architecture/text.md#implemented-word-boundaries), so `don't`, `main.cpp`, `2.5` and a single emoji are one word each, and a run of kanji, of hiragana or of katakana is a word of its own: `設定を変更する` is `設定`, `を`, `変更` and `する`. What is in no word, such as punctuation, counts as one word per run.

A move to the left skips the preceding spaces and then goes to the start of the word before them; an LF reached without skipping anything is one step of its own, so the caret stops at a line start before joining the previous line. A move to the right steps over one LF at the caret, or goes to the end of the word at the caret and past the spaces after it. From inside a word, either move goes to that word's own edge. No dictionary is used, so a word written in two scripts, such as `見る`, is two words.

`text_word_at` returns the word that holds an offset, or the run of spaces or punctuation there; at a line's end it is the line's last one. `text_word_selection` gives the selection of a [double click](#place-the-caret-with-the-pointer) and its drag.

## Undo and redo

On the runtime facade, every text field, a TextInput as well as a TextEditor, undoes its own text: Ctrl+Z steps back, and Ctrl+Y or Ctrl+Shift+Z forward. Each step goes through the field's command as `Change::edited()`, so a bound field needs nothing more, a state's rules still check it, and a rejected one changes nothing and can be tried again.

- **What is a step.** Typing is one step until a new word begins after white space, and a run of Backspace or of Delete is one. A paste, a cut, an erased word or selection, a committed composition and a text an agent sets are steps of their own. A caret move between two edits ends a step but is none, and neither is a rejected edit or an uncommitted preedit. Undo restores the selection too.
- **The host's own history comes after.** The field takes the key only while it has a step. Otherwise `RuntimeUpdate::consumed` is false and the host can undo in its document, except while the key repeats or the field composes.
- **Where the steps end.** Steps belong to the `owner` of the `TextEditState`, so they wait while another field has focus. A text that changes without an edit in the field, such as one the host loads or a number that Enter reformats, leaves no step that fits. The runtime keeps up to 200 steps for each of the 32 owners edited last, in memory only.

A host that records text in its own history, as the [Inspector](inspector-hierarchy.md#undo-and-redo) does, sets `RuntimeOptions::text_undo` to false. Otherwise each step would also enter the host's history as a new edit.

A host without the runtime keeps one `TextHistory` from `<kumihimo/input/text_history.hpp>` for each owner. Report each accepted edit with `record(before, after, change)`. Request what `undo(state)` or `redo(state)` returns through the field's command, and call `undone()` or `redone()` once it is accepted.

## Caret geometry

`layout_text_carets(shaper, text, style, constraints)` in `<kumihimo/text/text_caret.hpp>` returns the `TextCaretLayout` of one Text box. Pass the same text, resolved `TextStyle` and content width that layout and paint use. Each `TextCaretLine` is one visual row: LF ends a hard line and wrapping ends a soft one, which is where the next row begins. Stops are grapheme cluster starts, also between the letters of a ligature, plus each hard line's end, with x taken from glyph pen positions or the line's measured advance.

- `line_of(offset)` returns the presenting row; a wrap boundary belongs to the following row.
- `caret(offset)` is a 1-unit-wide, line-height-tall rectangle relative to the Text box, for candidate-window placement or a host-drawn caret.
- `offset_at(row, x)` and `offset_at(point)` return the nearest stop, clamped to the existing rows.
- `character_at(point)` is the start of the cluster drawn there, whichever half of it the point is on, or the end of a hard row past its text.
- `line_end(row)` is the last offset that presents on that row: a soft row ends at its last stop.
- `range(begin, end)` returns one rectangle per row presenting part of the byte range, in either order. A row continued by the range reaches its `right` edge, the measured end of its text; a selected LF adds half a line height, so selected breaks and empty rows stay visible.

Geometry assumes left-to-right rows and does not reorder bidirectional text; offsets inside a grapheme cluster present at its start.

## Paint the caret and selection

On the runtime facade, set [`RuntimeOptions::text_editing`](../architecture/ui-model.md#implemented-c-runtime-facade) and `Runtime::frame()` shows both for every text field, in the text's color, blinking on the time `advance()` is given. Advance again at `caret_changes_at()`; the [Settings starter](settings-starter.md#run-in-a-windows-window) does so with one timer. Do not paint them a second time.

A host on the runtime that wants another look, such as its own colors, leaves the option unset and passes its editing state to `Runtime::frame_with()`. It returns the accepted frame with that state painted in, and takes every text's glyphs from the accepted frame instead of shaping them again. The [Inspector](inspector-hierarchy.md#notes-text-editor) does so. A host that paints its own frames presents editing state through `PaintInput::text_editing`. Both take at most one `TextEditingPaint` per Text node. Give the editor's `<id>-value` node, `selection` rectangles from `range(anchor, caret)` and the `caret` rectangle from `caret(caret)`, all relative to the value's content box, with their colors. Paint draws the selection after the node's background and border and before its glyphs, and the caret after them, with the node's opacity, visibility and recorded clip, so the presentation stays inside a scrolled card and below popups. During composition pass `preedit_underlines` of the preedit and its clauses instead of a selection, which underlines the clause being converted more strongly. Present nothing for an editor without focus.

`CaretBlink` in `<kumihimo/input/caret_blink.hpp>` says when a blinking caret is shown, on the host's clock in seconds. It reads no clock and requests no frame.

- Call `restart(now)` on the first frame that shows the caret in another field or for a new revision of its state, so a caret that moves or types is shown at once.
- Leave `caret` out of the `TextEditingPaint` while `visible(now)` is false, and keep the selection. Only paint changes, not styles or layout.
- Paint again at `changes_at(now)`, for example with one timer; between changes no frame is needed.
- It blinks every 0.53 seconds and stops, with the caret shown, 5 seconds after the last restart, so an idle window rests. `CaretBlinkOptions` takes the platform's settings, such as `GetCaretBlinkTime` and `SPI_GETCARETTIMEOUT` on Windows; an interval of zero or infinity does not blink.

Editing presentation is host state and no part of the document or semantics. A [Replay recording](../architecture/replay.md#implemented-prototype-playback) carries it as positions: `ReplayEditing`, or `ReplayReload::text_editing` with a replacement view, names the value node, the caret, the selection or preedit and how the caret blinks. Playback and [snapshot bundles](inspector-hierarchy.md#snapshot-bundles) then show it again. `Runtime::record()` records it for `RuntimeOptions::text_editing`; a host that paints its own frames adds it, as the Inspector does.

## Place the caret with the pointer

`TextPointerDispatcher` in `<kumihimo/input/text_pointer.hpp>` captures one pointer over every TextInput and TextEditor in a snapshot. Dispatch it before ordinary pointer routing.

- A primary press on the editor or one of its parts, other than `<id>-label`, captures the pointer, returns the owner as `focus` and reports the press position as `point`, with `extend` when Shift is held. `text_pointer_target` answers whether a position would start one, for example to show an I-beam cursor. Disabled editors are not targets.
- Each move of the captured pointer and its primary release report the position with `extend`, so the press stays the anchor. Positions outside the editor still report; caret lookup clamps them to its rows.
- `value` names the `<id>-value` Text. Map `point` into its content box, take `offset_at` from its caret layout and request `TextEditSelection{extend ? anchor : offset, offset}` through the editor's command. Skip a selection equal to the observed one and do not request one while a composition is open.
- `words` marks a double click: a second press of the same pointer on the same field, at most 4 units from the first and within the time the constructor takes, 500 ms by default, by the timestamps of the events. Pass the platform's setting, such as `GetDoubleClickTime`; zero turns double clicks off. Request `text_word_selection(state, offset, extend)` with the `character_at` of `point`. The press selects the word without the spaces after it, and its drag whole words in either direction, always with the first. Shift, a move away, a key, a wheel or `PointerCancel` begins a new count, and so does the press after a double click.
- `PointerCancel` ends capture and keeps the last selection. Keyboard, text and logical input end capture unconsumed; KeyUp, Scroll and other pointers pass through. Call `refresh` at each accepted replacement: capture survives edits and ends when the editor disappears, changes command or becomes ineligible.

## Semantics and document vocabulary

A TextEditor projects the additive `text_editor` role, named by its label through `labelled_by`, and carries `value`: the presented text with its LF bytes, including any preedit. While enabled it exposes focus and one ordinary `activate` action; a disabled editor stays exposed with its value but without actions or focus. Label, value and selection Text are presentational.

In UI JSON v1, `edit_role` gains `text_editor` with the same `edit_value` and activate requirements as the other edit roles. The role and its value round trip in Semantic JSON v1, Replay v1/v2 and inspection/invariant targets; JSON strings escape LF as `\u000a`. Older readers reject the new role.

## Wire input

On the runtime facade the runtime routes every key below to the editor's command as `Change::edited()`, including Home/End and Up/Down by presented row from the caret layout and the column that successive Up/Down keep. A host without the runtime maps them itself:

- Keep the ordinary `PointerDispatcher` and `FocusDispatcher`. The editor is one Tab stop, and Tab still moves focus rather than inserting text. Activating it supplies no edit payload.
- While it is focused, map committed `TextInput`, Backspace/Delete, Left/Right and Control+A to revision-addressed `TextEditRequest`s as for a TextInput, before navigation. Control+Left/Right map to word moves, extending with Shift, and Control+Backspace/Delete to word erasure.
- Map Enter (optionally with Shift) to `TextEditInsert{"\n"}` and Control+Home/End to buffer-end `TextEditMove`s.
- For Home/End and Up/Down, build the caret layout from the accepted view and request a `TextEditSelection` at the row start, `line_end` or `offset_at(row ± 1, x)`, keeping the anchor when Shift is held. Retain the x where vertical movement began while the state keeps the revision that movement produced, so a short row does not lose the column.
- Dispatch pointers through `TextPointerDispatcher` before ordinary routing, as above.
- Execute each request through the editor's command and recompose. A rejected command leaves the accepted text unchanged.

## Build and check

```powershell
cmake --build build --config Debug --target kumihimo_runtime_tests kumihimo_scroll_tests kumihimo_text_edit_tests kumihimo_text_caret_tests kumihimo_text_editor_tests kumihimo_text_pointer_tests kumihimo_caret_blink_tests kumihimo_text_history_tests kumihimo_paint_tests kumihimo_inspector_hierarchy
ctest --test-dir build -C Debug -R '^(runtime|scroll|text_edit|text_caret|text_editor|text_pointer|caret_blink|text_history|paint|inspector_hierarchy\..+)$' --output-on-failure --no-tests=error
```

The [logical editing](../../tests/input/text_edit_tests.cpp), [caret geometry](../../tests/text/text_caret_tests.cpp), [text pointer](../../tests/input/text_pointer_tests.cpp), [caret blink](../../tests/input/caret_blink_tests.cpp), [text history](../../tests/input/text_history_tests.cpp), [paint](../../tests/render/paint_tests.cpp) and [TextEditor](../../tests/input/text_editor_tests.cpp) owner tests cover LF editing and CR rejection, line modes, word moves and erasure, hard/soft rows, stops, ranges and clamped lookups, cluster stops, pointer targets, capture, double clicks and replacement, the times a caret blinks, undo and redo steps, editing paint order and validation, generated parts, wrapped presentation, preedit, semantics, Tab order, UI/Semantic JSON, inspection/invariant targets, Replay v1/v2 and lowering rejection.

Triple-click line selection, a scrollbar for a limited field, bidirectional caret movement, native editable accessibility and physical-input validation are not included. [Support](../reference/support-matrix.md) owns validation scope.
