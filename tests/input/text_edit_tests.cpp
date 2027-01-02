#include <kumihimo/input/text_edit.hpp>
#include "../check.hpp"
#include <iostream>
#include <limits>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;
namespace {
template<class T> void apply(TextEditState& state, T operation, TextEditPolicy policy = {}) {
    auto result = edit_text(state, {state.owner, state.revision, std::move(operation)}, policy);
    check(bool(result), "Valid logical edit rejected");
    state = std::move(*result.value);
}
void scalar_edits() {
    auto state = *make_text_edit_state(1, "A日本😀Z").value;
    check(state.caret == 12 && state.anchor == 12 && state.revision == 1, "Initial byte indices");
    apply(state, TextEditMove{TextMove::left});
    check(state.caret == 11, "Move past ASCII");
    apply(state, TextEditMove{TextMove::left, true});
    check(state.anchor == 11 && state.caret == 7, "Supplementary scalar selection");
    apply(state, TextEditInsert{"語"});
    check(state.text == "A日本語Z" && state.caret == 10, "Replace reverse selection");
    apply(state, TextEditErase{});
    check(state.text == "A日本Z" && state.caret == 7, "Backspace removes one scalar");
    apply(state, TextEditMove{TextMove::home});
    apply(state, TextEditErase{TextErase::forward});
    check(state.text == "日本Z" && state.caret == 0, "Forward deletion");
    apply(state, TextEditMove{TextMove::right, true});
    check(state.caret == 3 && state.anchor == 0, "Extended scalar move");
    apply(state, TextEditMove{TextMove::right});
    check(state.caret == 3 && state.anchor == 3, "Right collapses selection");
    apply(state, TextEditSelection{7, 0});
    apply(state, TextEditMove{TextMove::left});
    check(state.anchor == 0 && state.caret == 0, "Left collapses reverse selection");
    apply(state, TextEditMove{TextMove::end, true});
    apply(state, TextEditErase{});
    check(state.text.empty() && state.anchor == 0 && state.caret == 0, "Erase selected buffer");
    apply(state, TextEditErase{});
    apply(state, TextEditErase{TextErase::forward});
    apply(state, TextEditMove{TextMove::right});
    check(state.text.empty(), "Empty boundaries are safe");
}
// Moves, erasure and selections take whole grapheme clusters, and no edit leaves the caret inside one.
void cluster_edits() {
    const std::string accent = "e\xcc\x81";                                    // e, U+0301 combining acute accent
    const std::string family = "\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7"; // Woman, ZWJ, girl
    const std::string japan = "\xf0\x9f\x87\xaf\xf0\x9f\x87\xb5";              // Regional indicators J, P
    const std::string ga = "\xe3\x81\x8b\xe3\x82\x99";                         // か, U+3099 combining voiced mark
    const auto text = accent + family + japan + ga;
    const std::vector<std::size_t> stops{0, 3, 14, 22, 28};
    auto state = *make_text_edit_state(2, text).value;
    for (std::size_t i = stops.size() - 1; i-- > 0;) {
        apply(state, TextEditMove{TextMove::left});
        check(state.caret == stops[i], "Left crosses one whole cluster");
    }
    for (std::size_t i = 1; i < stops.size(); ++i) {
        apply(state, TextEditMove{TextMove::right, true});
        check(state.anchor == 0 && state.caret == stops[i], "Right extends by one whole cluster");
    }
    apply(state, TextEditMove{TextMove::right});
    for (std::size_t i = stops.size() - 1; i-- > 0;) {
        apply(state, TextEditErase{});
        check(state.text == text.substr(0, stops[i]) && state.caret == stops[i], "Backspace removes a whole cluster");
    }
    apply(state, TextEditInsert{text});
    apply(state, TextEditMove{TextMove::home});
    for (std::size_t i = 1; i < stops.size(); ++i) {
        apply(state, TextEditErase{TextErase::forward});
        check(state.text == text.substr(stops[i]) && state.caret == 0, "Delete removes a whole cluster");
    }

    apply(state, TextEditInsert{text});
    apply(state, TextEditSelection{1, 7});
    check(state.anchor == 0 && state.caret == 14, "A range grows to the clusters it touches");
    apply(state, TextEditSelection{18, 1});
    check(state.anchor == 22 && state.caret == 0, "A reverse range grows in both directions");
    apply(state, TextEditSelection{10, 10});
    check(state.anchor == 3 && state.caret == 3, "A caret inside a cluster goes to its start");

    // Edits that join the text around the caret into one cluster leave the caret after it.
    auto joined = *make_text_edit_state(3, "\xcc\x81x").value;
    apply(joined, TextEditMove{TextMove::home});
    apply(joined, TextEditInsert{"e"});
    check(joined.text == accent + "x" && joined.anchor == 3 && joined.caret == 3, "Insertion before a mark");
    joined = *make_text_edit_state(4, japan.substr(0, 4) + "x" + japan.substr(4)).value;
    apply(joined, TextEditSelection{5, 5});
    apply(joined, TextEditErase{});
    check(joined.text == japan && joined.anchor == 8 && joined.caret == 8, "Erasure between flag halves");
    joined = *make_text_edit_state(5, "\xe3\x82\x99").value;
    apply(joined, TextEditMove{TextMove::home});
    apply(joined, TextCompositionStart{});
    apply(joined, TextCompositionCommit{joined.composition->id, ga.substr(0, 3)});
    check(joined.text == ga && joined.anchor == 6 && joined.caret == 6, "Commit before a mark");

    const auto words = "a " + accent + "b !\xcc\x81 " + family; // The mark after ! does not begin a word.
    check(text_word_right(words, 0) == 2 && text_word_right(words, 2) == 7 && text_word_right(words, 7) == 11 &&
              text_word_right(words, 11) == words.size() && text_word_left(words, words.size()) == 11 &&
              text_word_left(words, 11) == 7 && text_word_left(words, 7) == 2,
          "Words hold whole clusters");
}
void rejected_requests() {
    const auto state = *make_text_edit_state(11, "é😀").value;
    auto reject = [&](TextEditRequest request, std::string_view code, std::string_view path,
                      TextEditPolicy policy = {}) {
        auto result = edit_text(state, request, policy);
        check(!result && has(result.diagnostics, code, path), "Located rejection required");
        check(state == *make_text_edit_state(11, "é😀").value, "Pure rejection preserves observation");
    };
    reject({12, 1, TextEditInsert{"x"}}, "stale_owner", "/edit/owner");
    reject({11, 0, TextEditInsert{"x"}}, "stale_revision", "/edit/revision");
    for (const auto index : {1u, 3u, 4u, 5u, 7u, std::numeric_limits<unsigned>::max()})
        reject({11, 1, TextEditSelection{index, 0}}, "invalid_selection", "/edit/selection");
    reject({11, 1, TextEditInsert{std::string("\xc0\xaf", 2)}}, "invalid_utf8", "/edit/text");
    reject({11, 1, TextEditInsert{"\n"}}, "multiline_text", "/edit/text");
    reject({11, 1, TextEditInsert{"\r"}}, "multiline_text", "/edit/text");
    reject({11, 1, TextEditInsert{std::string(max_text_edit_bytes, 'a')}}, "text_too_long", "/edit/text");
    reject({11, 1, TextEditMove{static_cast<TextMove>(99)}}, "invalid_operation", "/edit/operation");
    reject({11, 1, TextEditErase{static_cast<TextErase>(99)}}, "invalid_operation", "/edit/operation");
    reject({11, 1, TextEditSelection{}}, "disabled_editor", "/edit", {false});
    reject({11, 1, TextEditInsert{"x"}}, "read_only_editor", "/edit", {true, true});
    reject({11, 1, TextEditErase{}}, "read_only_editor", "/edit", {true, true});
    check(bool(edit_text(state, {11, 1, TextEditMove{}}, {true, true})), "Read-only navigation allowed");
    auto moved = *edit_text(state, {11, 1, TextEditMove{TextMove::home}}).value;
    check(!edit_text(moved, {11, 1, TextEditInsert{"x"}}), "Selection-only changes invalidate old requests");
    moved.revision = std::numeric_limits<std::uint64_t>::max();
    check(has(edit_text(moved, {11, moved.revision, TextEditInsert{"x"}}).diagnostics, "revision_exhausted",
              "/edit/revision"),
          "Revision cannot wrap");
    moved.anchor = 1;
    check(!edit_text(moved, {11, moved.revision, TextEditMove{}}), "Malformed observations reject");
    check(!make_text_edit_state(0, "x") && !make_text_edit_state(1, "x\n"), "Creation validation");
    auto full = *make_text_edit_state(1, std::string(max_text_edit_bytes, 'x')).value;
    apply(full, TextEditSelection{0, full.text.size()});
    apply(full, TextEditInsert{std::string(max_text_edit_bytes, 'y')});
    check(full.text.size() == max_text_edit_bytes, "Bounds account for selected replacement bytes");
}
void japanese_composition() {
    auto state = *make_text_edit_state(21, "名前😀").value;
    apply(state, TextEditSelection{3, 6}); // Replace 前 through the composition.
    const auto selected = state;
    apply(state, TextCompositionStart{});
    check(state.composition && state.composition->id == state.revision && state.composition->begin == 3 &&
              state.composition->end == 6 && state.text == selected.text && state.anchor == 3 && state.caret == 6,
          "Start captures the selection without changing committed bytes");
    const auto id = state.composition->id;
    apply(state, TextCompositionUpdate{id, "にほ", 6});
    apply(state, TextCompositionUpdate{id, "にほんご", 12});
    check(state.text == "名前😀" && state.composition->preedit == "にほんご", "Updates change only preedit");
    auto shown = *display_text_edit(state).value;
    check(shown.composing && shown.text == "名にほんご😀" && shown.preedit_begin == 3 && shown.preedit_end == 15 &&
              shown.caret == 15 && shown.anchor == 15,
          "Display splices preedit over the captured range");
    apply(state, TextCompositionUpdate{id, "日本語", 3});
    check(display_text_edit(state).value->caret == 6, "Display caret follows the preedit caret");
    auto clauses = state;
    apply(clauses, TextCompositionUpdate{id, "日本語", 0, {{0, 6, true}, {6, 9}}});
    check(display_text_edit(clauses).value->clauses == std::vector<PreeditClause>{{3, 9, true}, {9, 12}},
          "Display clauses address the presented text");
    apply(clauses, TextCompositionUpdate{id, "にほんご", 12});
    check(clauses.composition->clauses.empty(), "An update replaces the clauses too");
    apply(state, TextCompositionCommit{id, "日本語"});
    check(!state.composition && state.text == "名日本語😀" && state.anchor == 12 && state.caret == 12,
          "Commit replaces the original range once");
    check(!edit_text(state, {21, state.revision, TextCompositionCommit{id, "x"}}) &&
              has(edit_text(state, {21, state.revision, TextCompositionCommit{id, "x"}}).diagnostics, "no_composition",
                  "/edit/composition"),
          "A duplicate commit for a closed composition fails");
    const auto plain = *display_text_edit(state).value;
    check(!plain.composing && plain.text == state.text && plain.caret == 12, "Display without composition");

    const auto before = state;
    apply(state, TextCompositionStart{});
    const auto second = state.composition->id;
    check(second != id, "Composition IDs are never reused within an owner");
    apply(state, TextCompositionUpdate{second, "😀", 4});
    apply(state, TextCompositionCancel{second});
    check(!state.composition && state.text == before.text && state.anchor == before.anchor &&
              state.caret == before.caret && state.revision == before.revision + 3,
          "Cancel discards preedit without a committed edit");
}
void composition_rejections() {
    auto state = *make_text_edit_state(31, "ab").value;
    apply(state, TextCompositionStart{});
    const auto open = state;
    const auto id = open.composition->id;
    auto reject = [&](decltype(TextEditRequest::operation) operation, std::string_view code, std::string_view path,
                      TextEditPolicy policy = {}, std::uint64_t revision = 0) {
        auto result = edit_text(open, {31, revision ? revision : open.revision, std::move(operation)}, policy);
        check(!result && has(result.diagnostics, code, path), "Located composition rejection required");
    };
    reject(TextEditInsert{"x"}, "composition_active", "/edit/operation");
    reject(TextEditMove{}, "composition_active", "/edit/operation");
    reject(TextEditSelection{0, 0}, "composition_active", "/edit/operation");
    reject(TextCompositionStart{}, "composition_active", "/edit/operation");
    reject(TextCompositionUpdate{id + 1, "x"}, "stale_composition", "/edit/composition");
    reject(TextCompositionUpdate{id, "x"}, "stale_revision", "/edit/revision", {}, open.revision - 1);
    reject(TextCompositionUpdate{id, "\xe3\x81", 0}, "invalid_utf8", "/edit/preedit");
    reject(TextCompositionUpdate{id, "a\nb", 0}, "multiline_text", "/edit/preedit");
    reject(TextCompositionUpdate{id, "あ", 1}, "invalid_composition", "/edit/caret");
    reject(TextCompositionUpdate{id, "あ", 4}, "invalid_composition", "/edit/caret");
    reject(TextCompositionUpdate{id, "あい", 6, {{0, 3}}}, "invalid_composition", "/edit/clauses");
    reject(TextCompositionUpdate{id, "あい", 6, {{0, 1}, {1, 6}}}, "invalid_composition", "/edit/clauses");
    reject(TextCompositionUpdate{id, "あい", 6, {{0, 3, true}, {3, 6, true}}}, "invalid_composition", "/edit/clauses");
    reject(TextCompositionUpdate{id, std::string(max_text_edit_bytes - 1, 'x')}, "text_too_long", "/edit/preedit");
    reject(TextCompositionCommit{id, std::string(max_text_edit_bytes - 1, 'x')}, "text_too_long", "/edit/text");
    reject(TextCompositionUpdate{id, "x"}, "read_only_editor", "/edit", {true, true});
    reject(TextCompositionCommit{id, "x"}, "disabled_editor", "/edit", {false});
    check(bool(edit_text(open, {31, open.revision, TextCompositionCancel{id}}, {false})) &&
              bool(edit_text(open, {31, open.revision, TextCompositionCancel{id}}, {true, true})),
          "Cancel closes a session under disabled or read-only policy");
    check(
        has(edit_text(*make_text_edit_state(31, "ab").value, {31, 1, TextCompositionStart{}}, {true, true}).diagnostics,
            "read_only_editor", "/edit"),
        "Read-only editors reject composition start");
    check(has(edit_text(*make_text_edit_state(31, "ab").value, {31, 1, TextCompositionCancel{1}}).diagnostics,
              "no_composition", "/edit/composition"),
          "Cancel without composition fails");
    auto malformed = open;
    malformed.composition->begin = 1;
    check(has(validate(malformed), "invalid_composition", "/edit/state/composition") && !display_text_edit(malformed),
          "Composition must retain the captured selection");
    malformed = open;
    malformed.composition->id = open.revision + 1;
    check(has(validate(malformed), "invalid_composition", "/edit/state/composition"),
          "Composition cannot start after its observation");
    malformed = open;
    malformed.composition->preedit = "あ";
    malformed.composition->caret = 2;
    check(has(validate(malformed), "invalid_composition", "/edit/state/composition/caret"),
          "Observed preedit caret must lie on a scalar boundary");
    check(validate(open).empty(), "Open composition observations validate");
}
void multiple_lines() {
    auto state = *make_text_edit_state(41, "ab\ncd", TextLines::multiple).value;
    check(state.lines == TextLines::multiple && state.caret == 5 && validate(state).empty(),
          "A multiple-line lifetime accepts LF and starts at the end");
    apply(state, TextEditInsert{"\n"});
    apply(state, TextEditInsert{"日本"});
    check(state.text == "ab\ncd\n日本" && state.caret == 12, "Enter inserts one LF like any other text");
    apply(state, TextEditSelection{3, 3});
    apply(state, TextEditErase{});
    check(state.text == "abcd\n日本" && state.caret == 2, "Backspace at a line start joins the lines");
    apply(state, TextEditMove{TextMove::end});
    apply(state, TextEditMove{TextMove::home, true});
    check(state.anchor == state.text.size() && state.caret == 0, "Home and End still address the buffer ends");
    apply(state, TextEditInsert{"x\ny"});
    check(state.text == "x\ny" && state.caret == 3, "Replacement text may span lines");
    const auto reject = [&](decltype(TextEditRequest::operation) operation, std::string_view code,
                            std::string_view path) {
        check(has(edit_text(state, {41, state.revision, std::move(operation)}).diagnostics, code, path),
              "Located multiple-line rejection required");
    };
    reject(TextEditInsert{"a\r\nb"}, "carriage_return", "/edit/text");
    reject(TextEditInsert{"\r"}, "carriage_return", "/edit/text");
    apply(state, TextCompositionStart{});
    const auto id = state.composition->id;
    reject(TextCompositionUpdate{id, "\r", 0}, "carriage_return", "/edit/preedit");
    apply(state, TextCompositionUpdate{id, "に\nほ", 4});
    check(display_text_edit(state).value->text == "x\nyに\nほ", "Preedit may present a line break");
    apply(state, TextCompositionCommit{id, "日\n本"});
    check(state.text == "x\ny日\n本" && !state.composition, "Commit may insert a line break");

    check(
        has(make_text_edit_state(41, "a\rb", TextLines::multiple).diagnostics, "carriage_return", "/edit/text") &&
            has(make_text_edit_state(41, "a", static_cast<TextLines>(7)).diagnostics, "invalid_lines", "/edit/lines") &&
            has(make_text_edit_state(41, "a\nb").diagnostics, "multiline_text", "/edit/text"),
        "Creation validates the line mode and its text");
    auto malformed = state;
    malformed.lines = TextLines::single;
    check(has(validate(malformed), "multiline_text", "/edit/text"), "A single-line observation cannot hold LF");
    malformed.lines = static_cast<TextLines>(7);
    check(has(validate(malformed), "invalid_state", "/edit/state/lines"), "Unknown line modes reject");
    auto single = *make_text_edit_state(42, "a").value;
    check(single.lines == TextLines::single &&
              has(edit_text(single, {42, 1, TextEditInsert{"\n"}}).diagnostics, "multiline_text", "/edit/text"),
          "Single-line lifetimes remain the default");
}
}
void word_edits() {
    const std::string text = "foo  bar//baz\n  qux";
    std::vector<std::size_t> right{0}, left{text.size()};
    while (right.back() < text.size()) right.push_back(text_word_right(text, right.back()));
    while (left.back() > 0) left.push_back(text_word_left(text, left.back()));
    check(right == std::vector<std::size_t>{0, 5, 8, 10, 13, 14, 16, 19},
          "Word right skips a word, or a run of punctuation, and its spaces and steps over one LF");
    check(left == std::vector<std::size_t>{19, 16, 14, 13, 10, 8, 5, 0},
          "Word left skips spaces and a word, stopping at a line start before stepping over its LF");
    const std::string japanese = "日本語。テスト";
    check(text_word_right(japanese, 0) == 9 && text_word_right(japanese, 9) == 12 &&
              text_word_left(japanese, 21) == 12 && text_word_left(japanese, 12) == 9,
          "CJK punctuation separates non-ASCII word runs");
    const std::string mixed = "設定を変更する";
    std::vector<std::size_t> forward{0}, backward{mixed.size()};
    while (forward.back() < mixed.size()) forward.push_back(text_word_right(mixed, forward.back()));
    while (backward.back() > 0) backward.push_back(text_word_left(mixed, backward.back()));
    check(forward == std::vector<std::size_t>{0, 6, 9, 15, 21} && backward == std::vector<std::size_t>{21, 15, 9, 6, 0},
          "A run of kanji or of hiragana is one word");
    const std::string latin = "don't open main.cpp 2.5"; // Punctuation between letters or digits is in the word.
    check(text_word_right(latin, 0) == 6 && text_word_right(latin, 11) == 20 && text_word_right(latin, 20) == 23 &&
              text_word_left(latin, 23) == 20 && text_word_left(latin, 20) == 11 && text_word_left(latin, 15) == 11 &&
              text_word_right(latin, 15) == 20 && text_word_left(latin, 4) == 0,
          "Words hold their inner punctuation, also from inside them");
    const std::string faces = "\xf0\x9f\x98\x80\xf0\x9f\x98\x80!"; // Two emoji
    check(text_word_right(faces, 0) == 4 && text_word_right(faces, 4) == 8 && text_word_left(faces, 9) == 8 &&
              text_word_left(faces, 8) == 4,
          "Each emoji is a word");
    check(text_word_left(text, 99) == 16 && text_word_right(text, 99) == text.size() && text_word_left("", 0) == 0 &&
              text_word_right("   ", 0) == 3,
          "Word offsets clamp to the text and cross space-only text");

    const auto at = [](std::string_view value, std::size_t offset) {
        const auto word = text_word_at(value, offset);
        return value.substr(word.begin, word.end - word.begin);
    };
    check(at(text, 0) == "foo" && at(text, 2) == "foo" && at(text, 3) == "  " && at(text, 9) == "//" &&
              at(text, 13) == "baz" && at(text, 14) == "  " && at(text, text.size()) == "qux" && at(text, 99) == "qux",
          "A word, or a run of spaces or punctuation, holds the offset, and the last one of its line holds the end");
    check(at(mixed, 3) == "設定" && at(mixed, 6) == "を" && at(mixed, 12) == "変更" && at(latin, 15) == "main.cpp" &&
              at(faces, 4) == "\xf0\x9f\x98\x80",
          "The word at an offset is the word that moves cross");
    check(text_word_at("a\n\nb", 2) == TextWord{2, 2} && text_word_at("", 0) == TextWord{0, 0},
          "An empty line has no word");

    auto words = *make_text_edit_state(22, "one two\n\nthree four", TextLines::multiple).value;
    const auto select = [&](std::size_t offset, bool extend) {
        const auto selection = text_word_selection(words, offset, extend);
        words.anchor = selection.anchor;
        words.caret = selection.caret;
        return std::pair{selection.anchor, selection.caret};
    };
    using Selected = std::pair<std::size_t, std::size_t>;
    check(select(5, false) == Selected{4, 7} && select(6, true) == Selected{4, 7}, "A double click selects its word");
    check(select(11, true) == Selected{4, 14} && select(8, true) == Selected{4, 8} &&
              select(1, true) == Selected{7, 0} && select(3, true) == Selected{7, 3} &&
              select(4, true) == Selected{4, 7},
          "A drag selects whole words in either direction and keeps the first");
    check(select(8, false) == Selected{8, 8} && select(10, true) == Selected{8, 14} &&
              select(8, true) == Selected{8, 8} && select(5, true) == Selected{8, 4} &&
              select(8, true) == Selected{8, 8},
          "A drag from an empty line returns to it");

    auto state = *make_text_edit_state(21, "foo bar baz").value;
    apply(state, TextEditMove{TextMove::word_left, true});
    check(state.anchor == 11 && state.caret == 8, "Extended word move keeps the anchor");
    apply(state, TextEditMove{TextMove::word_left});
    check(state.anchor == 4 && state.caret == 4, "A word move collapses at the moved caret");
    apply(state, TextEditErase{TextErase::word_forward});
    check(state.text == "foo baz" && state.caret == 4, "Word forward erasure removes a word and its spaces");
    apply(state, TextEditMove{TextMove::end});
    apply(state, TextEditErase{TextErase::word_backward});
    check(state.text == "foo " && state.caret == 4, "Word backward erasure removes the preceding word");
    apply(state, TextEditSelection{1, 3});
    apply(state, TextEditErase{TextErase::word_backward});
    check(state.text == "f " && state.caret == 1, "Word erasure removes a nonempty selection only");
    auto lines = *make_text_edit_state(22, "ab\ncd", TextLines::multiple).value;
    apply(lines, TextEditSelection{3, 3});
    apply(lines, TextEditErase{TextErase::word_backward});
    check(lines.text == "abcd" && lines.caret == 2, "Word backward erasure at a line start joins the lines");
    check(has(edit_text(lines, {22, lines.revision, TextEditErase{static_cast<TextErase>(99)}}).diagnostics,
              "invalid_operation", "/edit/operation"),
          "Unknown erase directions reject with an empty selection");
}

int main() {
    try {
        scalar_edits();
        cluster_edits();
        rejected_requests();
        japanese_composition();
        composition_rejections();
        multiple_lines();
        word_edits();
    } catch (const std::exception& failure) {
        std::cerr << failure.what() << '\n';
        return 1;
    }
}
