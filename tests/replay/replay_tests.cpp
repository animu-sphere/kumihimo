#include <kumihimo/replay/replay.hpp>
#include <map>
#include "../check.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <utility>

using kumihimo::test::check;
using kumihimo::test::has;
using namespace std::chrono_literals;

namespace {

kumihimo::UiNode button(std::string id, std::string caption, std::string action) {
    kumihimo::UiNode label;
    label.kind = kumihimo::NodeKind::text;
    label.id = id + "-label";
    label.properties["text"] = std::move(caption);
    kumihimo::UiNode result;
    result.id = std::move(id);
    result.events["activate"] = std::move(action);
    result.children.push_back(std::move(label));
    return result;
}

kumihimo::UiNode focusable(kumihimo::UiNode node, bool disabled = false) {
    node.properties["focusable"] = true;
    if (disabled) node.properties["disabled"] = true;
    return node;
}

kumihimo::UiDocument menu(std::vector<kumihimo::UiNode> buttons) {
    kumihimo::UiDocument document;
    document.root.id = "menu";
    document.root.children = std::move(buttons);
    return document;
}

// Preorder styles for a root followed by button/label pairs.
std::vector<kumihimo::ResolvedStyle> menu_styles(std::size_t buttons) {
    std::vector<kumihimo::ResolvedStyle> styles(1 + 2 * buttons);
    styles[0].padding = {12, 12, 12, 12};
    styles[0].gap = 8;
    styles[0].background = {0.05f, 0.05f, 0.05f, 1};
    for (std::size_t i = 0; i < buttons; ++i) {
        auto& style = styles[1 + 2 * i];
        style.padding = {8, 8, 8, 8};
        style.background = {0.2f, 0.3f, 0.5f, 1};
        style.align = kumihimo::Align::center;
    }
    return styles;
}

kumihimo::ReplayRecording recording() {
    kumihimo::ReplayRecording result;
    result.context = {{"start-game", "quit-game"}};
    result.viewport = {200, 120};
    result.document = menu({button("start", "Start", "start-game"), button("quit", "Quit", "quit-game")});
    result.styles = menu_styles(2);
    return result;
}

kumihimo::Point center(const kumihimo::ReplayBox& box) {
    const auto& rect = box.border_box;
    return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
}

kumihimo::ReplayOutput play(const kumihimo::ReplayRecording& recording) {
    kumihimo::PlaceholderTextShaper text;
    auto result = kumihimo::play_replay(recording, text);
    check(result && result.diagnostics.empty(), "Valid replay rejected");
    return std::move(*result.value);
}

kumihimo::Result<kumihimo::ReplayOutput> play_invalid(const kumihimo::ReplayRecording& recording) {
    kumihimo::PlaceholderTextShaper text;
    auto result = kumihimo::play_replay(recording, text);
    check(!result && !result.diagnostics.empty(), "Invalid replay produced output");
    return result;
}

// Clicks, drag-out, resize, and reload through the ordinary tree/layout/paint/pointer path.
kumihimo::ReplayRecording interaction() {
    auto result = recording();
    const auto initial = play(result);
    check(initial.generations.size() == 1 && !initial.generations[0].step && initial.actions.empty(),
          "Initial replay must settle one generation without actions");
    // Preorder: menu 0, start 1, start-label 2, quit 3, quit-label 4.
    const auto start = center(initial.generations[0].boxes.at(1));
    const auto quit = center(initial.generations[0].boxes.at(3));
    std::chrono::microseconds time{0};
    const auto at = [&](auto data) { return kumihimo::InputEvent{time += 1us, std::move(data)}; };
    auto& steps = result.steps;
    steps.push_back(at(kumihimo::PointerDown{{1}, start}));  // 0
    steps.push_back(at(kumihimo::PointerUp{{1}, start}));    // 1: start-game
    steps.push_back(at(kumihimo::PointerDown{{1}, quit}));   // 2
    steps.push_back(at(kumihimo::PointerMove{{1}, {1, 1}})); // 3: drag out
    steps.push_back(at(kumihimo::PointerUp{{1}, {1, 1}}));   // 4: no action
    steps.push_back(kumihimo::ReplayResize{{300, 160}});     // 5: generation 1
    steps.push_back(at(kumihimo::PointerDown{{1}, quit}));   // 6
    steps.push_back(at(kumihimo::PointerUp{{1}, quit}));     // 7: quit-game
    steps.push_back(at(kumihimo::PointerDown{{1}, start}));  // 8: held across reload
    steps.push_back(kumihimo::ReplayReload{menu({button("resume", "Resume", "start-game")}), menu_styles(1)}); // 9
    steps.push_back(at(kumihimo::PointerUp{{1}, start}));   // 10: press was cleared
    steps.push_back(at(kumihimo::PointerDown{{1}, start})); // 11
    steps.push_back(at(kumihimo::PointerUp{{1}, start}));   // 12: start-game from resume
    return result;
}

void playback_observes_geometry_paint_and_actions() {
    const auto recording = interaction();
    const auto output = play(recording);
    check(output.generations.size() == 3, "Initial, resize, and reload generations expected");
    check(!output.generations[0].step && output.generations[1].step == 5u && output.generations[2].step == 9u,
          "Generations must name their producing steps");
    const auto& before = output.generations[0];
    const auto& resized = output.generations[1];
    check(before.boxes.size() == 5 && resized.boxes.size() == 5 && output.generations[2].boxes.size() == 3,
          "Every displayed node must be observed");
    check(before.boxes[0].border_box.size.width == 200 && resized.boxes[0].border_box.size.width == 300,
          "Resize must relayout the root at the new viewport");
    check(before.boxes[1].border_box.size.width == 176 && resized.boxes[1].border_box.size.width == 276,
          "Stretched buttons must follow the new viewport");
    check(before.boxes[2].parent == 1 && before.boxes[2].padding == kumihimo::Edges{},
          "Box observations must keep parent indices and edges");
    check(before.paint.commands.size() == 5 && before.paint != resized.paint,
          "Each generation must own its full paint list");

    const std::vector<kumihimo::ReplayAction> expected{
        {1, 0, "activate", "start-game", 1, "start"},
        {7, 1, "activate", "quit-game", 3, "quit"},
        {12, 2, "activate", "start-game", 1, "resume"},
    };
    check(output.actions == expected, "Replay must preserve action order, steps, generations, and identities");
    check(output.semantics.size() == 3 && !output.semantics[0].step && output.semantics[1].step == 5u &&
              output.semantics[2].generation == 2 && output.semantics[2].nodes.size() == 2 &&
              output.semantics[2].nodes[1].name == "Resume",
          "Each generation must be projected once when no command runs");
    check(output == play(recording), "Repeated playback must be identical");
    check(kumihimo::compare_replay(output, play(recording)).empty(), "Identical playback must compare clean");
}

void compatible_pointer_policy_replays_replacements() {
    auto source = recording();
    source.document.root.children[0].properties["focusable"] = true;
    const auto point = center(play(source).generations[0].boxes[1]);
    source.steps = {kumihimo::InputEvent{1us, kumihimo::PointerDown{{1}, point}}};
    for (int i = 0; i < 3; ++i) {
        auto view = source.document;
        view.root.children[0].children[0].properties["text"] = std::string("Frame ") + std::to_string(i);
        source.steps.push_back(kumihimo::ReplayReload{std::move(view), source.styles});
    }
    source.steps.push_back(kumihimo::InputEvent{2us, kumihimo::PointerUp{{1}, point}});
    source.steps.push_back(kumihimo::InputEvent{3us, kumihimo::PointerUp{{1}, point}});
    check(play(source).actions.empty(), "Legacy replay must cancel held presses on compatible reloads");
    source.policy.compatible_pointer = true;
    auto output = play(source);
    check(output.generations.size() == 4 &&
              output.actions == std::vector<kumihimo::ReplayAction>{{4, 3, "activate", "start-game", 1, "start"}} &&
              output == play(source),
          "Opted-in replay must preserve a compatible press exactly once in the current generation");

    auto keyboard = source;
    keyboard.steps.resize(4);
    keyboard.steps.push_back(kumihimo::ReplayFocus{kumihimo::AuthorIdTarget{"start"}});
    keyboard.steps.push_back(kumihimo::InputEvent{2us, kumihimo::Activate{}});
    const auto command = play(keyboard).actions;
    check(command.size() == 1 && command[0].action == output.actions[0].action &&
              command[0].binding == output.actions[0].binding && command[0].id == output.actions[0].id &&
              command[0].node == output.actions[0].node && command[0].generation == output.actions[0].generation,
          "Compatible pointer and keyboard activation must target the same ordinary command and generation");

    source.steps.insert(source.steps.begin() + 2, kumihimo::InputEvent{1us, kumihimo::PointerCancel{{1}}});
    check(play(source).actions.empty(), "Replayed capture loss must not revive after later reloads");
    source.steps.erase(source.steps.begin() + 2);
    auto& incompatible = std::get<kumihimo::ReplayReload>(source.steps[2]);
    incompatible.document.root.children[0].events["activate"] = "quit-game";
    check(play(source).actions.empty(), "An incompatible binding must cancel even if a later reload restores it");
    source.version = kumihimo::replay_host_version;
    check(play(source).actions.empty(), "The pointer policy must have the same cancellation behavior in replay v2");

    source = recording();
    source.version = kumihimo::replay_host_version;
    source.policy.compatible_pointer = true;
    source.environment.host = {{"telemetry", "menu"}};
    source.steps = {kumihimo::InputEvent{1us, kumihimo::PointerDown{{1}, point}},
                    kumihimo::ReplayHostUpdate{{"telemetry", "menu", 1, kumihimo::ReplayReadiness::loading, false},
                                               {source.document, source.styles}},
                    kumihimo::ReplayHostUpdate{{"telemetry", "menu", 1, kumihimo::ReplayReadiness::ready, true},
                                               {source.document, source.styles}},
                    kumihimo::InputEvent{2us, kumihimo::PointerUp{{1}, point}}};
    output = play(source);
    check(output.actions == std::vector<kumihimo::ReplayAction>{{3, 2, "activate", "start-game", 1, "start"}},
          "V2 host telemetry replacements must preserve capture in the same ordinary dispatcher");
    auto initial = source;
    initial.steps.clear();
    kumihimo::PlaceholderTextShaper text;
    auto session = kumihimo::ReplaySession::open(initial, text);
    check(static_cast<bool>(session), "Compatible pointer replay session must open");
    for (const auto& step : source.steps)
        check(static_cast<bool>(session.value->apply(step)), "Compatible pointer replay session must accept each step");
    check(session.value->output() == output && session.value->recording() == source,
          "Incremental host replacements must reproduce whole-recording capture and observations");
}

// A scroll step routes against the current snapshot and settles a generation at the new offset; a click
// then targets the moved button.
void scroll_steps_relayout_before_clicks() {
    auto scrolled = recording();
    scrolled.document = menu({button("start", "Start", "start-game"), button("options", "Options", "start-game"),
                              button("quit", "Quit", "quit-game")});
    scrolled.styles = menu_styles(3);
    scrolled.styles[0].overflow = kumihimo::Overflow::scroll;
    scrolled.viewport = {200, 60};
    scrolled.steps = {kumihimo::InputEvent{1us, kumihimo::Scroll{{100, 30}, {0, 1000}}}};
    const auto first = play(scrolled);
    check(first.generations.size() == 2 && first.generations[1].step == 0u, "A scroll step must settle a generation");
    const auto& before = first.generations[0].boxes;
    const auto& after = first.generations[1].boxes;
    check(before[0].scroll && before[0].scroll->offset == kumihimo::Point{} && after[0].scroll &&
              after[0].scroll->offset.y > 0 && after[0].scroll->offset.y == after[0].scroll->extent.height - 60,
          "The routed offset must clamp at the root's limit");
    check(after[1].border_box.origin.y == before[1].border_box.origin.y - after[0].scroll->offset.y,
          "Children must move by the routed offset");

    // Preorder: menu 0, start 1, options 3, quit 5.
    const auto quit = center(after.at(5));
    scrolled.steps.push_back(kumihimo::InputEvent{2us, kumihimo::PointerDown{{1}, quit}});
    scrolled.steps.push_back(kumihimo::InputEvent{3us, kumihimo::PointerUp{{1}, quit}});
    const auto output = play(scrolled);
    check(output.actions == std::vector<kumihimo::ReplayAction>{{2, 1, "activate", "quit-game", 5, "quit"}},
          "A click after scrolling must target the moved button");
    check(output == play(scrolled), "Repeated scroll playback must be identical");

    auto expected = output;
    expected.generations[1].boxes[0].scroll->offset.y -= 1;
    const auto diagnostics = kumihimo::compare_replay(expected, output, 0.5f);
    check(diagnostics.size() == 1 && has(diagnostics, "replay_mismatch", "/generations/1/boxes/0/scroll"),
          "Scroll geometry must be compared within the geometry tolerance");
    check(kumihimo::compare_replay(expected, output, 1).empty(), "Scroll tolerance must accept the difference");

    auto bad = scrolled;
    bad.steps = {kumihimo::InputEvent{2us, kumihimo::Scroll{{100, 30}, {0, 5}}},
                 kumihimo::InputEvent{1us, kumihimo::PointerMove{{1}, {1, 1}}}};
    check(has(play_invalid(bad).diagnostics, "event_order", "/steps/1/timestamp"),
          "Pointer steps must not run backwards after a scroll step");
    bad.steps = {kumihimo::InputEvent{2us, kumihimo::PointerMove{{1}, {1, 1}}},
                 kumihimo::InputEvent{1us, kumihimo::Scroll{{100, 30}, {0, 5}}}};
    check(has(play_invalid(bad).diagnostics, "event_order", "/steps/1/timestamp"),
          "Scroll steps must share the pointer timestamp stream");
    bad.steps = {kumihimo::InputEvent{1us, kumihimo::Scroll{{100, 30}, {0, std::numeric_limits<float>::infinity()}}}};
    check(has(play_invalid(bad).diagnostics, "invalid_number", "/steps/0/delta/y"), "Scroll deltas must be validated");
}

// Commands move focus and activate through focus dispatch, request what clicks request, and are observed
// in semantic projections; settled generations recover focus.
void logical_commands_match_clicks_and_semantics() {
    auto keyboard = recording();
    keyboard.document =
        menu({focusable(button("start", "Start", "start-game")), focusable(button("quit", "Quit", "quit-game"))});
    const auto initial = play(keyboard);
    // Preorder: menu 0, start 1, start-label 2, quit 3, quit-label 4.
    const auto start = center(initial.generations[0].boxes.at(1));
    const auto quit = center(initial.generations[0].boxes.at(3));
    std::chrono::microseconds time{0};
    const auto at = [&](auto data) { return kumihimo::InputEvent{time += 1us, std::move(data)}; };
    auto clicks = keyboard;
    clicks.steps = {at(kumihimo::PointerDown{{1}, quit}), at(kumihimo::PointerUp{{1}, quit}),
                    at(kumihimo::PointerDown{{1}, start}), at(kumihimo::PointerUp{{1}, start})};
    auto& steps = keyboard.steps;
    steps.push_back(at(kumihimo::FocusNext{}));                         // 0: start
    steps.push_back(at(kumihimo::Navigate{kumihimo::Direction::down})); // 1: quit
    steps.push_back(at(kumihimo::Activate{}));                          // 2: quit-game
    steps.push_back(at(kumihimo::FocusNext{}));                         // 3: wraps to start
    steps.push_back(at(kumihimo::Activate{}));                          // 4: start-game
    steps.push_back(at(kumihimo::Cancel{}));                            // 5: no binding
    steps.push_back(at(kumihimo::PointerDown{{1}, quit}));              // 6
    steps.push_back(at(kumihimo::PointerUp{{1}, quit}));                // 7: quit-game, focus stays
    steps.push_back(at(kumihimo::Navigate{kumihimo::Direction::down})); // 8: quit
    steps.push_back(kumihimo::ReplayReload{
        // 9: restored by ID
        menu({focusable(button("resume", "Resume", "start-game")), focusable(button("quit", "Quit", "quit-game"))}),
        menu_styles(2)});
    steps.push_back(kumihimo::ReplayReload{// 10: quit disabled
                                           menu({focusable(button("resume", "Resume", "start-game")),
                                                 focusable(button("quit", "Quit", "quit-game"), true)}),
                                           menu_styles(2)});
    steps.push_back(at(kumihimo::Activate{})); // 11: start-game from resume
    const auto output = play(keyboard);

    const auto pointer = play(clicks).actions;
    check(output.actions.size() == 4 && pointer.size() == 2, "Commands and clicks must request one action each");
    for (std::size_t i = 0; i < pointer.size(); ++i) {
        const auto& command = output.actions[i];
        check(command.binding == pointer[i].binding && command.action == pointer[i].action &&
                  command.node == pointer[i].node && command.id == pointer[i].id,
              "Commands must request exactly what clicks on the same buttons request");
    }
    const std::vector<kumihimo::ReplayAction> expected{
        {2, 0, "activate", "quit-game", 3, "quit"},
        {4, 0, "activate", "start-game", 1, "start"},
        {7, 0, "activate", "quit-game", 3, "quit"},
        {11, 2, "activate", "start-game", 1, "resume"},
    };
    check(output.actions == expected, "Command actions must keep their steps, generations, and identities");

    // Initial, six commands, the Navigate at step 8, two reload generations, and the final Activate.
    const auto& semantics = output.semantics;
    check(semantics.size() == 11, "Semantics must be observed per generation and per command step");
    const std::vector<std::optional<std::size_t>> observed{std::nullopt, 0u, 1u, 2u, 3u, 4u, 5u, 8u, 9u, 10u, 11u};
    const std::vector<std::optional<std::uint32_t>> focus{std::nullopt, 1u, 3u, 3u, 1u, 1u, 1u, 3u, 3u, 1u, 1u};
    for (std::size_t i = 0; i < semantics.size(); ++i) {
        check(semantics[i].step == observed[i] && semantics[i].focused == focus[i],
              "Each observation must name its step and the focus after it");
        std::size_t focused = 0;
        for (const auto& entry : semantics[i].nodes) focused += entry.focused;
        check(focused == (focus[i] ? 1u : 0u), "Exactly the focused eligible entry must report focus");
    }
    const auto& first = semantics[0].nodes;
    check(first.size() == 3 && first[0].role == kumihimo::SemanticRole::root && first[0].id == "menu" &&
              first[1].node == 1 && first[1].role == kumihimo::SemanticRole::button && first[1].name == "Start" &&
              first[1].name_source == kumihimo::NameSource::content && first[1].parent == 0 && first[1].focusable &&
              first[1].actions == std::vector<kumihimo::SemanticAction>{{"activate", "start-game"}} &&
              first[2].node == 3 && first[2].id == "quit",
          "Entries must own preorder indices, roles, names, state, and actions");
    check(semantics[1].nodes[1].focused && !semantics[1].nodes[2].focused, "FocusNext must focus Start");
    check(semantics[8].generation == 1 && semantics[8].nodes[2].focused && semantics[8].nodes[1].name == "Resume",
          "A reload must restore focus by author ID");
    const auto& disabled = semantics[9].nodes[2];
    check(semantics[9].generation == 2 && !disabled.enabled && !disabled.focusable && !disabled.focused &&
              disabled.actions.empty() && semantics[9].nodes[1].focused,
          "Focus on a disabled button must recover to an eligible one, which is projected");
    check(output == play(keyboard), "Repeated command playback must be identical");

    auto bad = keyboard;
    bad.steps = {kumihimo::InputEvent{2us, kumihimo::PointerMove{{1}, {1, 1}}},
                 kumihimo::InputEvent{1us, kumihimo::FocusNext{}}};
    check(has(play_invalid(bad).diagnostics, "event_order", "/steps/1/timestamp"),
          "Command steps must share the pointer timestamp stream");
    bad.steps = {kumihimo::InputEvent{2us, kumihimo::FocusNext{}},
                 kumihimo::InputEvent{1us, kumihimo::Scroll{{1, 1}, {0, 1}}}};
    check(has(play_invalid(bad).diagnostics, "event_order", "/steps/1/timestamp"),
          "Scroll steps must not run backwards after a command step");

    // Semantic warnings are located per observation and returned with the output.
    auto unnamed = keyboard;
    unnamed.document.root.children[0].children.clear();
    unnamed.styles = menu_styles(2);
    unnamed.styles.erase(unnamed.styles.begin() + 2);
    unnamed.steps = {kumihimo::InputEvent{1us, kumihimo::FocusNext{}}};
    kumihimo::PlaceholderTextShaper text;
    const auto warned = kumihimo::play_replay(unnamed, text);
    check(warned && warned.diagnostics.size() == 2, "Semantic warnings must accompany the output");
    for (const auto& [diagnostic, path] :
         {std::pair{warned.diagnostics[0], "/nodes/1"}, std::pair{warned.diagnostics[1], "/steps/0/nodes/1"}}) {
        check(diagnostic.code == "missing_name" && diagnostic.severity == kumihimo::Severity::warning &&
                  diagnostic.path == path,
              "Semantic warnings must be located under their observation");
    }
}

// Preorder: menu 0, start 1, options 3, quit 5, in a root scroll box that shows only part of the list.
kumihimo::ReplayRecording scrolled_menu() {
    auto result = recording();
    result.document =
        menu({focusable(button("start", "Start", "start-game")), focusable(button("options", "Options", "start-game")),
              focusable(button("quit", "Quit", "quit-game"))});
    result.styles = menu_styles(3);
    result.styles[0].overflow = kumihimo::Overflow::scroll;
    result.viewport = {200, 60};
    return result;
}

float offset(const kumihimo::ReplayGeneration& generation) { return generation.boxes[0].scroll->offset.y; }

// Focus moved by a command or focus step is revealed under the host reveal policy, and a focus step's
// fixture-identity target is resolved in the current generation.
void reveal_policy_scrolls_focus_into_view() {
    auto keyboard = scrolled_menu();
    keyboard.policy.reveal_focus = true;
    keyboard.steps = {kumihimo::InputEvent{1us, kumihimo::FocusPrevious{}},                    // 0: quit, revealed
                      kumihimo::ReplayFocus{kumihimo::AuthorIdTarget{"start"}},                // 1: start, revealed
                      kumihimo::ReplayFocus{kumihimo::AuthorIdTarget{"start"}},                // 2: unchanged
                      kumihimo::InputEvent{2us, kumihimo::Navigate{kumihimo::Direction::up}}}; // 3: stays
    const auto output = play(keyboard);
    check(output.generations.size() == 3 && output.generations[1].step == 0u && output.generations[2].step == 1u,
          "Each reveal that changes an offset must settle a generation for its step");
    const auto& revealed = output.generations[1];
    const auto viewport = revealed.boxes[0].border_box;
    const auto quit = revealed.boxes.at(5).border_box;
    check(offset(output.generations[0]) == 0 && offset(revealed) > 0 &&
              quit.origin.y + quit.size.height <= viewport.size.height + 0.001f,
          "FocusPrevious must scroll the last button into view");
    const auto start = output.generations[2].boxes.at(1).border_box;
    check(offset(output.generations[2]) < offset(revealed) && start.origin.y >= -0.001f && start.origin.y <= 0.001f,
          "Focusing Start by author ID must scroll back just far enough to show it");

    const std::vector<std::optional<std::size_t>> observed{std::nullopt, 0u, 1u, 2u, 3u};
    const std::vector<std::size_t> generation{0, 1, 2, 2, 2};
    const std::vector<std::optional<std::uint32_t>> focus{std::nullopt, 5u, 1u, 1u, 1u};
    check(output.semantics.size() == observed.size(), "Reveals must not observe the pre-reveal generation");
    for (std::size_t i = 0; i < observed.size(); ++i) {
        check(output.semantics[i].step == observed[i] && output.semantics[i].generation == generation[i] &&
                  output.semantics[i].focused == focus[i],
              "Focus and command steps must be observed in the generation that reveals them");
    }
    check(output == play(keyboard), "Repeated reveal playback must be identical");

    keyboard.policy.reveal_focus = false;
    const auto unrevealed = play(keyboard);
    check(unrevealed.generations.size() == 1 && unrevealed.semantics.size() == 5 &&
              unrevealed.semantics[1].focused == 5u && unrevealed.semantics[2].focused == 1u,
          "Without the policy, focus moves without scrolling");

    auto bad = scrolled_menu();
    bad.steps = {kumihimo::ReplayFocus{kumihimo::AuthorIdTarget{"missing"}}};
    check(has(play_invalid(bad).diagnostics, "target_not_found", "/steps/0/target"), "Missing targets must fail");
    bad.steps = {kumihimo::ReplayFocus{kumihimo::AuthorIdTarget{"start-label"}}};
    check(has(play_invalid(bad).diagnostics, "not_focusable", "/steps/0/target"),
          "A focus step must apply programmatic focus eligibility");
    bad.document.root.children[2].properties["disabled"] = true;
    bad.steps = {kumihimo::ReplayFocus{kumihimo::SemanticTarget{kumihimo::SemanticRole::button, "Quit"}}};
    check(has(play_invalid(bad).diagnostics, "disabled_target", "/steps/0/target"),
          "A disabled focus target must fail");
    bad = scrolled_menu();
    bad.steps = {kumihimo::ReplayFocus{kumihimo::PathTarget{{7}}}};
    check(has(play_invalid(bad).diagnostics, "target_not_found", "/steps/0/target/children/0"),
          "Path diagnostics must be located under the step");
}

// A reload resets offsets, so under the reveal policy its recovered focus, restored by author ID or in
// place of a removed button, is revealed before the reload's single generation is recorded.
void reload_reveals_recovered_focus() {
    auto keyboard = scrolled_menu();
    keyboard.policy.reveal_focus = true;
    auto shorter = scrolled_menu();
    shorter.document.root.children.pop_back();
    shorter.styles.resize(5);
    keyboard.steps = {kumihimo::InputEvent{1us, kumihimo::FocusPrevious{}},       // 0: quit, revealed
                      kumihimo::ReplayReload{keyboard.document, keyboard.styles}, // 1: quit restored
                      kumihimo::ReplayReload{shorter.document, shorter.styles}};  // 2: quit removed
    const auto output = play(keyboard);
    check(output.generations.size() == 4 && output.generations[2].step == 1u && output.generations[3].step == 2u,
          "A revealing reload must settle exactly one generation");
    const auto in_view = [](const kumihimo::ReplayGeneration& generation, std::size_t box) {
        const auto viewport = generation.boxes[0].border_box;
        const auto rect = generation.boxes.at(box).border_box;
        return offset(generation) > 0 && rect.origin.y >= -0.001f &&
               rect.origin.y + rect.size.height <= viewport.size.height + 0.001f;
    };
    check(in_view(output.generations[2], 5), "Focus restored by a reload must be revealed");
    check(in_view(output.generations[3], 3), "Focus recovered beside a removed button must be revealed");
    const std::vector<std::optional<std::uint32_t>> focus{std::nullopt, 5u, 5u, 3u};
    check(output.semantics.size() == focus.size(), "Each reload must be observed once, after its reveal");
    for (std::size_t i = 0; i < focus.size(); ++i) {
        check(output.semantics[i].generation == i && output.semantics[i].focused == focus[i],
              "Reload observations must report the revealed generation and recovered focus");
    }
    check(output == play(keyboard), "Repeated reload reveal playback must be identical");

    keyboard.policy.reveal_focus = false;
    const auto unrevealed = play(keyboard);
    check(unrevealed.generations.size() == 3 && offset(unrevealed.generations[1]) == 0 &&
              offset(unrevealed.generations[2]) == 0 && unrevealed.semantics[2].focused == 5u &&
              unrevealed.semantics[3].focused == 3u,
          "Without the policy, a reload recovers focus without scrolling");
}

void compatible_capture_observes_only_settled_reveal() {
    auto source = scrolled_menu();
    source.policy = {true, true, true};
    source.steps = {kumihimo::InputEvent{1us, kumihimo::FocusPrevious{}}};
    const auto point = center(play(source).generations.back().boxes[5]);
    source.steps.push_back(kumihimo::InputEvent{2us, kumihimo::PointerDown{{1}, point}});
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    source.steps.push_back(kumihimo::InputEvent{3us, kumihimo::PointerUp{{1}, point}});
    const auto output = play(source);
    check(output.generations.size() == 3 && offset(output.generations.back()) > 0 &&
              output.actions == std::vector<kumihimo::ReplayAction>{{3, 2, "activate", "quit-game", 5, "quit"}},
          "Capture must see the final revealed presentation, not a fully clipped intermediate reload layout");
    check(output == play(source), "Compatible capture with focus reveal must replay deterministically");
}

// Under the reveal policy a resize keeps focus that was in view in view, in the resize's one generation,
// but leaves focus the user scrolled away from out of view.
void resize_keeps_visible_focus_in_view() {
    auto keyboard = scrolled_menu();
    keyboard.policy.reveal_focus = true;
    keyboard.steps = {kumihimo::InputEvent{1us, kumihimo::FocusPrevious{}},               // 0: quit, revealed
                      kumihimo::ReplayResize{{200, 40}},                                  // 1: quit kept in view
                      kumihimo::InputEvent{2us, kumihimo::Scroll{{100, 20}, {0, -1000}}}, // 2: scrolled to top
                      kumihimo::ReplayResize{{200, 30}}};                                 // 3: quit stays hidden
    const auto output = play(keyboard);
    check(output.generations.size() == 5 && output.generations[2].step == 1u && output.generations[4].step == 3u,
          "A revealing resize must settle exactly one generation");
    const auto in_view = [](const kumihimo::ReplayGeneration& generation, std::size_t box) {
        const auto viewport = generation.boxes[0].border_box;
        const auto rect = generation.boxes.at(box).border_box;
        return rect.origin.y >= -0.001f && rect.origin.y + rect.size.height <= viewport.size.height + 0.001f;
    };
    check(in_view(output.generations[1], 5) && output.generations[2].boxes[0].border_box.size.height == 40 &&
              offset(output.generations[2]) > offset(output.generations[1]) && in_view(output.generations[2], 5),
          "A resize that hides visible focus must reveal it");
    check(offset(output.generations[3]) == 0 && offset(output.generations[4]) == 0 &&
              !in_view(output.generations[4], 5),
          "A resize must not reveal focus that was already out of view");
    check(output.semantics.size() == 5 && output.semantics[2].generation == 2 && output.semantics[2].focused == 5u,
          "A revealing resize must be observed once, after its reveal");
    check(output == play(keyboard), "Repeated resize reveal playback must be identical");

    keyboard.policy.reveal_focus = false;
    const auto unrevealed = play(keyboard);
    check(unrevealed.generations.size() == 4 && !in_view(unrevealed.generations[1], 5),
          "Without the policy, a resize never reveals focus");

    // A fractional gap leaves the revealed Quit within float rounding of the viewport edge; it is still in
    // view, so the resize must reveal it again.
    auto fractional = scrolled_menu();
    fractional.policy.reveal_focus = true;
    fractional.styles[0].gap = 8.2f;
    fractional.viewport = {200, 50};
    fractional.steps = {kumihimo::InputEvent{1us, kumihimo::FocusPrevious{}}, kumihimo::ReplayResize{{200, 40}}};
    const auto rounded = play(fractional);
    check(rounded.generations.size() == 3 && in_view(rounded.generations[1], 5) && in_view(rounded.generations[2], 5),
          "Focus revealed within rounding of the viewport edge must stay in view across a resize");
}

// A semantic action step requests what a click requests, even for a button scrolled out of view, and
// ambiguous or unexposed targets fail.
void semantic_action_steps_match_clicks() {
    auto automation = scrolled_menu();
    automation.steps = {
        kumihimo::ReplaySemanticAction{kumihimo::SemanticTarget{kumihimo::SemanticRole::button, "Quit"}},
        kumihimo::InputEvent{1us, kumihimo::Scroll{{100, 30}, {0, 1000}}},
        kumihimo::ReplaySemanticAction{kumihimo::AuthorIdTarget{"start"}}};
    const auto output = play(automation);
    const std::vector<kumihimo::ReplayAction> expected{
        {0, 0, "activate", "quit-game", 5, "quit"},
        {2, 1, "activate", "start-game", 1, "start"},
    };
    check(output.actions == expected, "Semantic action steps must request the button's activation");
    check(output.semantics.size() == 2, "Semantic action steps must not move focus or add observations");

    auto clicks = scrolled_menu();
    const auto quit = center(play(clicks).generations[0].boxes.at(5));
    clicks.steps = {kumihimo::InputEvent{1us, kumihimo::Scroll{{100, 30}, {0, 1000}}}};
    const auto scrolled_quit = center(play(clicks).generations[1].boxes.at(5));
    check(quit.y > 60, "Quit must start outside the viewport");
    clicks.steps.push_back(kumihimo::InputEvent{2us, kumihimo::PointerDown{{1}, scrolled_quit}});
    clicks.steps.push_back(kumihimo::InputEvent{3us, kumihimo::PointerUp{{1}, scrolled_quit}});
    const auto click = play(clicks).actions.at(0);
    check(click.binding == expected[0].binding && click.action == expected[0].action &&
              click.node == expected[0].node && click.id == expected[0].id,
          "A semantic action must equal a click on the same button");

    auto bad = scrolled_menu();
    bad.steps = {kumihimo::ReplaySemanticAction{kumihimo::AuthorIdTarget{"menu"}}};
    check(has(play_invalid(bad).diagnostics, "unsupported_action", "/steps/0/binding"),
          "A target without the binding must fail");
    bad.steps = {kumihimo::ReplaySemanticAction{kumihimo::AuthorIdTarget{"quit"}, "cancel"}};
    check(has(play_invalid(bad).diagnostics, "unsupported_action", "/steps/0/binding"),
          "An unexposed binding must fail");
    bad.document.root.children[1].children[0].properties["text"] = std::string("Start");
    bad.steps = {kumihimo::ReplaySemanticAction{kumihimo::SemanticTarget{kumihimo::SemanticRole::button, "Start"}}};
    check(has(play_invalid(bad).diagnostics, "ambiguous_target", "/steps/0/target"),
          "Ambiguous role/name targets must fail");
}

// A primary press focuses a focusable press owner under the host press policy, without revealing it.
void press_policy_focuses_without_reveal() {
    auto pointer = scrolled_menu();
    pointer.document.root.children[0].properties["focusable"] = false;
    pointer.policy = {true, true};
    const auto initial = play(pointer).generations[0].boxes;
    const auto& options = initial.at(3).border_box;
    check(options.origin.y < 60 && options.origin.y + options.size.height > 60, "Options must be partly visible");
    const kumihimo::Point partly{100, (options.origin.y + 60) / 2};
    const auto start = center(initial.at(1));
    std::chrono::microseconds time{0};
    const auto at = [&](auto data) { return kumihimo::InputEvent{time += 1us, std::move(data)}; };
    pointer.steps = {at(kumihimo::PointerDown{{1}, partly}),                                     // 0: focus options
                     at(kumihimo::PointerUp{{1}, partly}),                                       // 1: start-game
                     at(kumihimo::PointerDown{{1}, partly, kumihimo::PointerButton::secondary}), // 2: no focus
                     at(kumihimo::PointerDown{{1}, start}),                                      // 3: not focusable
                     at(kumihimo::PointerUp{{1}, start}),                                        // 4: start-game
                     at(kumihimo::FocusNext{})};                                                 // 5: quit, revealed
    const auto output = play(pointer);
    check(output.generations.size() == 2 && output.generations[1].step == 5u,
          "Presses must not reveal; the following command must");
    check(output.semantics.size() == 3 && output.semantics[1].step == 0u && output.semantics[1].focused == 3u &&
              output.semantics[2].step == 5u && output.semantics[2].generation == 1 &&
              output.semantics[2].focused == 5u,
          "Only a press that moves focus must be observed");
    check(output.actions.size() == 2 && output.actions[0].id == "options" && output.actions[1].id == "start",
          "Press focus must not change activation");

    pointer.policy.press_focus = false;
    check(play(pointer).semantics[1].step == 5u, "Without the policy, presses must not focus");
}

kumihimo::ReplaySession open(kumihimo::ReplayRecording recording) {
    static kumihimo::PlaceholderTextShaper text;
    auto result = kumihimo::ReplaySession::open(std::move(recording), text);
    check(result && result.diagnostics.empty(), "Valid session rejected");
    return std::move(*result.value);
}

kumihimo::NodeHandle resolve(const kumihimo::ReplaySession& session, const kumihimo::InspectionTarget& target) {
    const auto captured = session.capture();
    check(captured.value.has_value(), "Capture of the current generation failed");
    const auto resolved = kumihimo::resolve_target(*captured.value, target);
    check(resolved.value.has_value(), "Target did not resolve in the captured generation");
    return *resolved.value;
}

// A recorded caret and selection are placed in each generation's own layout, blink on its clock alone and last until
// the next such step or a replacement view.
void text_editing_is_shown_again() {
    using kumihimo::DrawRect;
    using kumihimo::ReplayEditing;
    using kumihimo::ReplayTextEditing;
    auto source = recording();
    const auto added = [](const kumihimo::ReplayGeneration& generation, const kumihimo::ReplayGeneration& plain) {
        std::vector<DrawRect> rects;
        auto at = plain.paint.commands.begin();
        for (const auto& command : generation.paint.commands)
            if (at != plain.paint.commands.end() && *at == command)
                ++at;
            else
                rects.push_back(std::get<DrawRect>(command));
        check(at == plain.paint.commands.end(), "Editing must keep the other commands");
        return rects;
    };
    const auto plain = play(source).generations[0];
    const auto origin = plain.boxes[2].border_box.origin;

    ReplayTextEditing editing{.node = "start-label", .caret = 4, .begin = 1, .end = 4};
    editing.caret_color = {1, 0, 0, 1};
    editing.range_color = {0, 1, 0, .5f};
    editing.blink = {0us, 500'000us, 1'000'000us};
    source.steps = {ReplayEditing{editing}, kumihimo::ReplayTick{600'000us}, ReplayEditing{},
                    kumihimo::ReplayReload{source.document, source.styles, {}, {}, editing},
                    kumihimo::ReplayReload{source.document, source.styles}};
    auto output = play(source);
    check(output.generations.size() == 6, "Each editing step must settle a generation");
    const auto shown = added(output.generations[1], plain);
    check(shown.size() == 2 && shown[0].color == *editing.range_color && shown[0].rect.size.width == 3 * 8 &&
              shown[0].rect.origin == kumihimo::Point{origin.x + 8, origin.y} &&
              shown[1].color == *editing.caret_color && shown[1].rect.origin.x == origin.x + 4 * 8,
          "The caret and the selection must be placed in the node's text");
    check(added(output.generations[2], plain).size() == 2, "Without an animation clock the caret must not blink");
    check(added(output.generations[3], plain).empty() && added(output.generations[4], plain).size() == 2 &&
              added(output.generations[5], plain).empty(),
          "An empty step and a replacement without editing must show none");
    check(output.generations[1].boxes == plain.boxes, "Editing must not change layout");

    source.environment.animation = kumihimo::ReplayAnimation::clock;
    check(added(play(source).generations[2], plain).size() == 1, "Under the clock the caret must blink");

    // Colors follow the text, and a preedit is underlined.
    editing = {.node = "start-label", .caret = 2, .begin = 0, .end = 2, .composing = true};
    source.steps = {ReplayEditing{editing}};
    const auto preedit = added(play(source).generations[1], plain);
    check(preedit.size() == 2 && preedit[0].rect.size == kumihimo::Size{16, 2} &&
              preedit[0].color == source.styles[2].color && preedit[1].color == source.styles[2].color,
          "A preedit must be underlined in the caret's color");

    const auto rejected = [&](ReplayTextEditing wrong, std::string_view code, std::string_view path) {
        source.steps = {ReplayEditing{std::move(wrong)}};
        check(has(play_invalid(source).diagnostics, code, path), "Invalid editing must be located");
    };
    rejected({.node = "absent"}, "target_not_found", "/steps/0/text_editing/node");
    rejected({.node = "start"}, "text_editing_node", "/steps/0/text_editing/node");
    rejected({.node = "start-label", .caret = 6}, "out_of_range", "/steps/0/text_editing/caret");

    // A rejected step keeps what the session shows.
    source.steps = {ReplayEditing{editing}};
    auto session = open(source);
    check(!session.apply(ReplayEditing{ReplayTextEditing{.node = "absent"}}) && !session.closed() &&
              session.text_editing() == editing && session.paint_without_editing() == plain.paint &&
              session.output().generations.size() == 2,
          "A rejected editing step must change nothing");
}

// Applying steps one at a time reproduces whole-recording playback, and the session's recording replays.
void session_steps_match_playback() {
    const auto whole = interaction();
    auto session = open(recording());
    for (const auto& step : whole.steps) {
        const auto applied = session.apply(step);
        check(applied && *applied.value + 1 == session.recording().steps.size(), "Session step rejected");
    }
    check(session.output() == play(whole), "Incremental steps must match whole-recording playback");
    check(play(session.recording()) == session.output(), "The session recording must replay its output");

    auto bad = recording();
    bad.version = 0;
    kumihimo::PlaceholderTextShaper text;
    const auto rejected = kumihimo::ReplaySession::open(bad, text);
    check(!rejected && has(rejected.diagnostics, "unsupported_version", "/version"), "Session version must be checked");
}

// A reload with requested offsets lays out at them and keeps recovered focus where it is, as a host that keeps its
// offsets presents the replacement; an empty set lays out at zero without revealing.
void reload_offsets_keep_requested_scroll() {
    auto keyboard = scrolled_menu();
    keyboard.policy.reveal_focus = true;
    auto at = [&](float y) {
        auto reload = kumihimo::ReplayReload{keyboard.document, keyboard.styles};
        reload.offsets = std::map<std::string, kumihimo::Point, std::less<>>{{"menu", {0, y}}};
        return reload;
    };
    auto none = kumihimo::ReplayReload{keyboard.document, keyboard.styles};
    none.offsets.emplace();
    keyboard.steps = {kumihimo::InputEvent{1us, kumihimo::FocusPrevious{}}, // 0: quit, revealed
                      at(10),                                               // 1: requested, quit kept unrevealed
                      none,                                                 // 2: zero, quit kept unrevealed
                      at(1000)};                                            // 3: clamped by layout
    const auto output = play(keyboard);
    check(output.generations.size() == 5, "Each reload with offsets must settle one generation");
    const auto revealed = offset(output.generations[1]);
    check(revealed > 10 && offset(output.generations[2]) == 10 && offset(output.generations[3]) == 0 &&
              offset(output.generations[4]) > revealed && offset(output.generations[4]) < 1000,
          "A reload must lay out at its requested offsets, clamped, without revealing focus");
    check(output.semantics.back().focused == 5u && output == play(keyboard),
          "Focus must be restored by author ID, and playback must repeat");

    auto bad = scrolled_menu();
    auto missing = kumihimo::ReplayReload{bad.document, bad.styles};
    missing.offsets = std::map<std::string, kumihimo::Point, std::less<>>{{"absent", {0, 1}}, {"menu", {0, 1}}};
    bad.steps = {missing};
    check(has(play_invalid(bad).diagnostics, "target_not_found", "/steps/0/offsets/0/id"),
          "An offset for a node the replacement lacks must be rejected");
}

void rejected_reload_preserves_requested_scroll() {
    const auto source = scrolled_menu();
    auto session = open(source);
    check(bool(session.apply(kumihimo::InputEvent{1us, kumihimo::Scroll{{100, 30}, {0, 1000}}})), "Scroll rejected");
    const auto scrolled = offset(session.output().generations.back());
    check(scrolled > 0, "The fixture must scroll before the rejected reload");

    const auto rejected = session.apply(kumihimo::ReplayReload{source.document, {}});
    check(!rejected && has(rejected.diagnostics, "style_count", "/steps/1/styles"), "Bad reload accepted");

    const auto before = session.output();
    const auto captured = session.capture();
    check(bool(captured), "Capture before the rejected replacement failed");
    auto bad_paint = kumihimo::ReplayReload{source.document, source.styles};
    bad_paint.styles[0].outline = kumihimo::Outline{.width = std::numeric_limits<float>::max(), .color = {0, 0, 0, 1}};
    const auto paint_rejected = session.apply(std::move(bad_paint));
    check(!paint_rejected && has(paint_rejected.diagnostics, "geometry_overflow", "/steps/1/nodes/0/outline"),
          "A replacement that cannot paint must be rejected");
    const auto retained = session.capture();
    check(!session.closed() && session.recording().steps.size() == 1 && session.output() == before && retained &&
              retained.value->generation == captured.value->generation,
          "The paint failure must preserve the current tree and accepted observations");

    check(bool(session.apply(kumihimo::ReplayTick{1us})), "The session must settle another step after rejection");
    check(offset(session.output().generations.back()) == scrolled,
          "The next layout must use the scroll offset from before the rejected reload");
    check(play(session.recording()) == session.output(), "The accepted steps must reproduce the scrolled session");
}

// An in-process consumer captures the current generation, acts through resolved handles that are recorded as
// fixture identities, and has stale and invalid steps rejected without changing the session.
void session_consumer_rejects_stale_targets() {
    auto keyboard = recording();
    keyboard.document =
        menu({focusable(button("start", "Start", "start-game")), focusable(button("quit", "Quit", "quit-game"))});
    auto session = open(keyboard);
    const auto quit = resolve(session, kumihimo::SemanticTarget{kumihimo::SemanticRole::button, "Quit"});
    check(session.invoke(quit).value == 0u && session.focus(quit).value == 1u, "Handle steps must be accepted");
    const auto& steps = session.recording().steps;
    const auto* focused = std::get_if<kumihimo::ReplayFocus>(&steps[1]);
    check(focused && std::get<kumihimo::AuthorIdTarget>(focused->target).id == "quit",
          "A handle must be recorded by author ID");
    const auto captured = session.capture();
    check(captured && captured.value->semantics.nodes[2].focused && captured.value->generation == quit.tree,
          "A capture must observe the current focus in the current tree");

    auto unnamed = focusable(button("anonymous", "Resume", "start-game"));
    unnamed.id.reset();
    check(session.apply(kumihimo::ReplayReload{
                            menu({std::move(unnamed), focusable(button("quit", "Quit", "quit-game"))}), menu_styles(2)})
                  .value == 2u,
          "Reload rejected");
    const auto unchanged = [&](std::size_t count, const kumihimo::ReplayOutput& before, const char* message) {
        check(!session.closed() && session.recording().steps.size() == count && session.output() == before, message);
    };
    auto before = session.output();
    auto stale = session.invoke(quit);
    check(!stale && has(stale.diagnostics, "stale_target", "/steps/3/target"), "A pre-reload handle must be stale");
    unchanged(3, before, "A stale handle must leave the session unchanged");
    stale = session.focus(quit);
    check(!stale && has(stale.diagnostics, "stale_target", "/steps/3/target"), "A stale focus handle must fail");

    const auto resume = resolve(session, kumihimo::PathTarget{{0}});
    check(session.focus(resume).value == 3u, "A current handle must be accepted after the reload");
    const auto* path = std::get_if<kumihimo::ReplayFocus>(&session.recording().steps[3]);
    check(path && std::get<kumihimo::PathTarget>(path->target).children == std::vector<std::uint32_t>{0},
          "A handle without an author ID must be recorded by path");

    before = session.output();
    auto rejected = session.apply(kumihimo::ReplaySemanticAction{kumihimo::AuthorIdTarget{"missing"}});
    check(!rejected && has(rejected.diagnostics, "target_not_found", "/steps/4/target"), "Missing target accepted");
    unchanged(4, before, "A missing target must leave the session unchanged");
    check(session.apply(kumihimo::InputEvent{5us, kumihimo::PointerMove{{1}, {1, 1}}}).value.has_value(),
          "Pointer step rejected");
    before = session.output();
    rejected = session.apply(kumihimo::InputEvent{4us, kumihimo::Activate{}});
    check(!rejected && has(rejected.diagnostics, "event_order", "/steps/5/timestamp"), "Backward time accepted");
    unchanged(5, before, "Backward time must leave the session unchanged");
    rejected = session.apply(kumihimo::ReplayResize{{-1, 100}});
    check(!rejected && has(rejected.diagnostics, "out_of_range", "/steps/5/viewport/width"), "Bad viewport accepted");
    unchanged(5, before, "A rejected resize must leave the session unchanged");
    rejected = session.apply(kumihimo::ReplayReload{recording().document, menu_styles(1)});
    check(!rejected && has(rejected.diagnostics, "style_count", "/steps/5/styles"), "Bad reload accepted");
    unchanged(5, before, "A rejected reload must leave the session unchanged");

    // The previous tree, viewport, and clock remain current after the rejections.
    check(session.invoke(resume).value == 5u &&
              session.apply(kumihimo::InputEvent{5us, kumihimo::Scroll{{1, 1}, {0, 1}}}),
          "The session must stay usable after rejections");
    check(session.output().generations.back().boxes[0].border_box.size.width == 200,
          "A rejected resize must not change the viewport");
    const std::vector<kumihimo::ReplayAction> expected{
        {0, 0, "activate", "quit-game", 3, "quit"},
        {5, 1, "activate", "start-game", 1, std::nullopt},
    };
    check(session.output().actions == expected, "Handle invocations must request their buttons' actions");
    check(play(session.recording()) == session.output(), "The consumer's recording must replay its output");
}

void comparison_locates_differences() {
    const auto actual = play(interaction());
    auto expected = actual;
    expected.generations[1].boxes[1].border_box.size.width += 0.25f;
    auto diagnostics = kumihimo::compare_replay(expected, actual);
    check(diagnostics.size() == 1 && has(diagnostics, "replay_mismatch", "/generations/1/boxes/1/border_box"),
          "Exact comparison must locate a geometry difference");
    check(kumihimo::compare_replay(expected, actual, 0.25f).empty(), "Declared tolerance must accept the difference");
    check(!kumihimo::compare_replay(expected, actual, 0.125f).empty(), "Smaller tolerance must reject the difference");
    expected = actual;
    expected.generations[0].boxes[1].clip = kumihimo::Rect{};
    diagnostics = kumihimo::compare_replay(expected, actual, 1);
    check(diagnostics.size() == 1 && has(diagnostics, "replay_mismatch", "/generations/0/boxes/1/clip"),
          "Clip presence must be compared");

    expected = actual;
    expected.generations[0].boxes[4].visible = false;
    expected.generations[2].step = 8;
    std::get<kumihimo::DrawRect>(expected.generations[0].paint.commands[0]).color.a = 0.5f;
    expected.actions[1].action = "start-game";
    expected.actions.pop_back();
    diagnostics = kumihimo::compare_replay(expected, actual, 1);
    check(diagnostics.size() == 5 && has(diagnostics, "replay_mismatch", "/generations/0/boxes/4/visible") &&
              has(diagnostics, "replay_mismatch", "/generations/2/step") &&
              has(diagnostics, "replay_mismatch", "/generations/0/paint/commands/0") &&
              has(diagnostics, "replay_mismatch", "/actions") && has(diagnostics, "replay_mismatch", "/actions/1"),
          "Tolerance must not hide non-geometry differences");

    expected = actual;
    expected.generations.pop_back();
    expected.generations[0].paint.commands.pop_back();
    diagnostics = kumihimo::compare_replay(expected, actual);
    check(diagnostics.size() == 2 && has(diagnostics, "replay_mismatch", "/generations") &&
              has(diagnostics, "replay_mismatch", "/generations/0/paint/commands"),
          "Count differences must be located");

    expected = actual;
    expected.semantics[1].focused = 1;
    expected.semantics[2].nodes[1].name = "Continue";
    expected.semantics[0].nodes.pop_back();
    diagnostics = kumihimo::compare_replay(expected, actual, 1);
    check(diagnostics.size() == 3 && has(diagnostics, "replay_mismatch", "/semantics/1/focused") &&
              has(diagnostics, "replay_mismatch", "/semantics/2/nodes/1") &&
              has(diagnostics, "replay_mismatch", "/semantics/0/nodes"),
          "Semantic differences must be located without geometry tolerance");
    expected = actual;
    expected.semantics.pop_back();
    diagnostics = kumihimo::compare_replay(expected, actual);
    check(diagnostics.size() == 1 && has(diagnostics, "replay_mismatch", "/semantics"),
          "Semantic observation counts must be compared");

    diagnostics = kumihimo::compare_replay(actual, actual, -1);
    check(diagnostics.size() == 1 && has(diagnostics, "out_of_range", "/geometry_tolerance"),
          "Negative tolerance accepted");
    diagnostics = kumihimo::compare_replay(actual, actual, std::numeric_limits<float>::quiet_NaN());
    check(diagnostics.size() == 1 && has(diagnostics, "invalid_number", "/geometry_tolerance"),
          "NaN tolerance accepted");
}

void invalid_recordings_are_located_without_output() {
    auto bad = recording();
    bad.version = 0;
    check(has(play_invalid(bad).diagnostics, "unsupported_version", "/version"), "Replay version must be checked");

    bad = recording();
    bad.steps.assign(kumihimo::max_replay_steps + 1, kumihimo::ReplayResize{{200, 120}});
    check(has(play_invalid(bad).diagnostics, "out_of_range", "/steps"), "Step bound must be enforced");

    bad = recording();
    bad.document.version = 2;
    check(has(play_invalid(bad).diagnostics, "unsupported_version", "/document/version"),
          "Initial document diagnostics must be relocated");

    bad = recording();
    bad.styles.pop_back();
    check(has(play_invalid(bad).diagnostics, "style_count", "/styles"), "Initial style count must be checked");

    bad = recording();
    bad.viewport.width = -1;
    check(has(play_invalid(bad).diagnostics, "out_of_range", "/viewport/width"), "Initial viewport must be checked");

    bad = recording();
    bad.steps = {kumihimo::InputEvent{1us, kumihimo::KeyDown{}}};
    check(has(play_invalid(bad).diagnostics, "unsupported_event", "/steps/0/event"),
          "Keys must be rejected; hosts translate them into commands");

    bad = recording();
    bad.steps = {kumihimo::InputEvent{2us, kumihimo::PointerMove{{1}, {1, 1}}}, kumihimo::ReplayResize{{100, 100}},
                 kumihimo::InputEvent{1us, kumihimo::PointerMove{{1}, {1, 1}}}};
    check(has(play_invalid(bad).diagnostics, "event_order", "/steps/2/timestamp"),
          "The timestamp stream must survive resize steps");

    bad = recording();
    bad.steps = {kumihimo::ReplayResize{{-1, 100}}};
    check(has(play_invalid(bad).diagnostics, "out_of_range", "/steps/0/viewport/width"), "Resize must be checked");

    bad = recording();
    bad.steps = {kumihimo::ReplayReload{recording().document, menu_styles(1)}};
    check(has(play_invalid(bad).diagnostics, "style_count", "/steps/0/styles"), "Reload style count must be checked");

    bad = recording();
    auto document = recording().document;
    document.version = 2;
    bad.steps = {kumihimo::ReplayReload{document, menu_styles(2)}};
    check(has(play_invalid(bad).diagnostics, "unsupported_version", "/steps/0/document/version"),
          "Reload document diagnostics must be relocated");

    bad = recording();
    bad.context.actions.erase("quit-game");
    check(!play_invalid(bad).value, "Undeclared actions must reject the recording");
}

void scale_and_time_settle_without_changing_logical_interaction() {
    auto replay = recording();
    replay.document.root.children[0].properties["focusable"] = true;
    kumihimo::PlaceholderTextShaper text;
    auto session = kumihimo::ReplaySession::open(replay, text);
    check(bool(session), "Scale/time session failed to open");
    check(bool(session.value->apply(kumihimo::InputEvent{10us, kumihimo::FocusNext{}})), "Focus failed");
    const auto captured = session.value->capture();
    const auto initial = session.value->output().generations[0];
    check(bool(session.value->apply(kumihimo::ReplayScale{2})), "Scale update failed");
    check(bool(session.value->apply(kumihimo::ReplayTick{25us})), "Time update failed");
    check(bool(session.value->apply(kumihimo::ReplayTick{25us})), "Equal animation times rejected");
    const auto output = session.value->output();
    check(output.generations.size() == 4 && output.generations[1].device_scale == 2 &&
              output.generations[2].animation_time == 25us,
          "Scale/time generation conditions lost");
    for (const auto& generation : output.generations)
        check(generation.boxes == initial.boxes && generation.paint == initial.paint &&
                  generation.viewport == replay.viewport,
              "Scale/tick changed logical geometry/paint");
    check(session.value->capture().value->generation == captured.value->generation &&
              session.value->output().semantics.back().focused == 1,
          "Update changed tree identity or focus");
    const auto accepted = session.value->recording();
    check(has(session.value->apply(kumihimo::ReplayTick{24us}).diagnostics, "event_order", "/steps/4/time") &&
              has(session.value->apply(kumihimo::ReplayScale{0}).diagnostics, "out_of_range", "/steps/4/scale") &&
              has(session.value->apply(kumihimo::ReplayScale{std::numeric_limits<float>::infinity()}).diagnostics,
                  "invalid_number", "/steps/4/scale"),
          "Invalid scale/time accepted");
    check(!session.value->closed() && session.value->recording() == accepted && session.value->output() == output,
          "Rejected updates changed session state");
    // The animation clock is independent of the input clock.
    check(bool(session.value->apply(kumihimo::InputEvent{11us, kumihimo::Activate{}})),
          "Tick advanced the input clock");
    check(session.value->output().actions.back().action == "start-game", "Scale/tick changed action eligibility");
    check(play(session.value->recording()) == session.value->output(), "Accepted scale/time steps do not reproduce");
    auto changed = output;
    changed.generations[2].animation_time = 26us;
    changed.generations[1].device_scale = 1;
    check(has(kumihimo::compare_replay(output, changed), "replay_mismatch", "/generations/2/animation_time") &&
              has(kumihimo::compare_replay(output, changed), "replay_mismatch", "/generations/1/device_scale"),
          "Comparison ignored scale/time differences");
}

std::vector<kumihimo::DrawRect> rects(const kumihimo::ReplayGeneration& generation) {
    std::vector<kumihimo::DrawRect> result;
    for (const auto& command : generation.paint.commands)
        if (const auto* rect = std::get_if<kumihimo::DrawRect>(&command)) result.push_back(*rect);
    return result;
}

void geometry_animation_moves_the_input_snapshot() {
    using namespace kumihimo;
    auto source = recording();
    source.environment.animation = ReplayAnimation::clock;
    source.document.root.children[0].properties["focusable"] = true;
    source.styles[0].padding = {};
    source.styles[0].direction = FlexDirection::row;
    source.styles[0].gap = 0;
    source.styles[0].overflow = Overflow::clip;
    for (auto index : {1, 3}) {
        source.styles[index].width = Dimension::points(40);
        source.styles[index].height = Dimension::points(24);
        source.styles[index].padding = {};
    }
    source.styles[1].transition = Transition{{.width = true, .transform = true}, 1, Easing::linear};
    auto targets = source.styles;
    targets[1].width = Dimension::points(80);
    targets[1].transform = {{120, 0}, {2, 1}};
    source.steps = {
        ReplayReload{source.document, targets},     ReplayTick{500ms}, InputEvent{1us, PointerDown{{1}, {110, 12}}},
        InputEvent{2us, PointerUp{{1}, {110, 12}}}, ReplayTick{1s},    InputEvent{3us, PointerDown{{1}, {201, 12}}},
        InputEvent{4us, PointerUp{{1}, {201, 12}}}};
    const auto animated = play(source);
    const auto& first = animated.generations[0];
    const auto& halfway = animated.generations[2];
    const auto& end = animated.generations[3];
    check(first.boxes == animated.generations[1].boxes && halfway.boxes[1].border_box == Rect{{60, 0}, {90, 24}} &&
              halfway.boxes[3].border_box.origin.x == 60 && end.boxes[1].border_box == Rect{{120, 0}, {160, 24}},
          "The sampled size lays out siblings while the transform only maps the presented subtree");
    check(halfway.boxes[2].border_box.origin.x >= 60 && halfway.boxes[2].clip == Rect{{0, 0}, {200, 120}},
          "The label inherits the transform and keeps its root clip");
    check(rects(halfway)[1].rect == Rect{{0, 0}, {60, 24}} &&
              std::find(halfway.paint.commands.begin(), halfway.paint.commands.end(),
                        DrawCommand{PushTransform{{1.5f, 0, 0, 1, 60, 0}}}) != halfway.paint.commands.end(),
          "The replay paint uses sampled allocation and the same mapping as observed bounds");
    check(animated.actions.size() == 1 && animated.actions.front().action == "start-game" &&
              animated.actions.front().generation == 2 && play(source) == animated,
          "The midpoint receives the click, the clipped part falls through and the run repeats");
    source.environment.animation = ReplayAnimation::fixed;
    const auto fixed = play(source);
    check(fixed.generations[1].boxes == end.boxes && fixed.actions.size() == 1 &&
              fixed.actions.front().action == "quit-game",
          "Fixed playback presents the target at reload and routes the same click against it");
}

void layout_transition_moves_the_input_snapshot() {
    using namespace kumihimo;
    auto source = recording();
    source.environment.animation = ReplayAnimation::clock;
    source.styles[0].padding = {};
    source.styles[0].direction = FlexDirection::row;
    source.styles[0].gap = 0;
    for (auto index : {1, 3}) {
        source.styles[index].width = Dimension::points(40);
        source.styles[index].height = Dimension::points(24);
        source.styles[index].padding = {};
    }
    source.styles[3].transition = Transition{{.layout = true}, 1, Easing::linear};
    auto targets = source.styles;
    targets[1].width = Dimension::points(80);
    source.steps = {ReplayReload{source.document, targets}, ReplayTick{500ms},
                    InputEvent{1us, PointerDown{{1}, {70, 12}}}, InputEvent{2us, PointerUp{{1}, {70, 12}}},
                    ReplayTick{1s}};
    const auto animated = play(source);
    check(animated.generations[1].boxes[3].border_box.origin.x == 40 &&
              animated.generations[2].boxes[3].border_box == Rect{{60, 0}, {40, 24}} &&
              animated.generations[3].boxes[3].border_box == Rect{{80, 0}, {40, 24}},
          "A box that transitions its layout moves from where it was shown to its new place");
    check(animated.generations[2].boxes[1].border_box == Rect{{0, 0}, {80, 24}},
          "Its sibling takes its new allocation at once");
    check(animated.actions.size() == 1 && animated.actions.front().action == "quit-game" &&
              animated.actions.front().generation == 2 && play(source) == animated,
          "Input finds the moving box where it is shown, and the run repeats");
    source.environment.animation = ReplayAnimation::fixed;
    const auto fixed = play(source);
    check(fixed.generations[1].boxes[3].border_box.origin.x == 80 && fixed.actions.size() == 1 &&
              fixed.actions.front().action == "start-game",
          "Fixed playback presents the new layout at reload");
}

// The root requests a moving procedural fill; Start eases its background over 100 ms when a reload recolors it.
// Steps: 0 tick 50 ms, 1 reload recoloring Start, 2 tick 100 ms, 3 tick 150 ms, 4 Activate on focused Start.
kumihimo::ReplayRecording animated(kumihimo::ReplayAnimation animation) {
    auto result = recording();
    result.environment.animation = animation;
    result.document.root.children[0].properties["focusable"] = true;
    result.styles[0].background_procedural =
        kumihimo::ProceduralFill{.shader = "kumihimo.test.wave",
                                 .time = .5f,
                                 .time_rate = 2,
                                 .named_parameters = kumihimo::NamedShaderParameters{{"amount", 11.f}},
                                 .parameter_animation = {{"amount", {.keyframes = {{0, 0.f}, {.125f, 5.f}}}}}};
    result.styles[1].transition = kumihimo::Transition{{.background = true}, .1f, kumihimo::Easing::linear};
    auto recolored = result.styles;
    recolored[1].background = {1, 0, 0, 1};
    result.steps.push_back(kumihimo::InputEvent{1us, kumihimo::FocusNext{}});
    result.steps.push_back(kumihimo::ReplayTick{50ms});
    result.steps.push_back(kumihimo::ReplayReload{result.document, recolored});
    result.steps.push_back(kumihimo::ReplayTick{100ms});
    result.steps.push_back(kumihimo::ReplayTick{150ms});
    result.steps.push_back(kumihimo::InputEvent{2us, kumihimo::Activate{}});
    return result;
}

void animation_clock_paints_recorded_time() {
    const auto fixed = play(animated(kumihimo::ReplayAnimation::fixed));
    const auto clock = play(animated(kumihimo::ReplayAnimation::clock));
    // Generations: initial, tick 50 ms, reload, tick 100 ms, tick 150 ms.
    check(fixed.generations.size() == 5 && clock.generations.size() == 5, "Animated replay generation count changed");
    const kumihimo::Color rest{0.2f, 0.3f, 0.5f, 1}, red{1, 0, 0, 1};
    const kumihimo::Color halfway{0.6f, 0.15f, 0.25f, 1};
    const float shader_times[] = {.5f, .6f, .6f, .7f, .8f};
    const float shader_amounts[] = {0, 2, 2, 4, 5};
    const kumihimo::Color clock_start[] = {rest, rest, rest, halfway, red};
    const kumihimo::Color fixed_start[] = {rest, rest, red, red, red};
    const auto near = [](kumihimo::Color a, kumihimo::Color b) {
        return std::abs(a.r - b.r) < 1e-6f && std::abs(a.g - b.g) < 1e-6f && std::abs(a.b - b.b) < 1e-6f && a.a == b.a;
    };
    for (std::size_t g = 0; g < 5; ++g) {
        const auto clocked = rects(clock.generations[g]);
        const auto still = rects(fixed.generations[g]);
        check(clocked.size() >= 2 && still.size() >= 2, "Animated replay lost its fills");
        check(clocked[0].procedural &&
                  clocked[0].procedural->time ==
                      float(double(.5f) +
                            2.0 * double(std::chrono::duration<double>(clock.generations[g].animation_time).count())),
              "Clock playback must evaluate the procedural fill at the generation's clock time");
        check(std::abs(clocked[0].procedural->time - shader_times[g]) < 1e-6f, "Unexpected evaluated shader time");
        check(still[0].procedural && still[0].procedural->time == .5f, "Fixed playback must paint at host time 0");
        check(clocked[0].procedural->named_parameters->at("amount") == kumihimo::ProceduralValue{shader_amounts[g]} &&
                  still[0].procedural->named_parameters->at("amount") == kumihimo::ProceduralValue{0.f},
              "Clock playback must sample parameter tracks at the recorded time and fixed playback at zero");
        check(near(clocked[1].color, clock_start[g]), "Clock playback must ease Start's background");
        check(still[1].color == fixed_start[g], "Fixed playback must paint the accepted target");
        // Only paint follows the clock: geometry and the clock observation itself are identical.
        check(clock.generations[g].boxes == fixed.generations[g].boxes &&
                  clock.generations[g].animation_time == fixed.generations[g].animation_time,
              "Animation evaluation changed geometry or the clock observation");
    }
    check(clock.semantics == fixed.semantics && clock.actions == fixed.actions && clock.actions.size() == 1,
          "Animation evaluation changed semantics or actions");
    check(play(animated(kumihimo::ReplayAnimation::clock)) == clock, "Clock playback is not reproducible");
    check(!kumihimo::compare_replay(fixed, clock).empty(), "Comparison ignored evaluated paint");

    // A session reproduces playback, and a rejected tick keeps the presented transition state.
    auto recorded = animated(kumihimo::ReplayAnimation::clock);
    auto steps = std::move(recorded.steps);
    recorded.steps.clear();
    kumihimo::PlaceholderTextShaper text;
    auto session = kumihimo::ReplaySession::open(recorded, text);
    check(bool(session), "Clock session failed to open");
    for (std::size_t i = 0; i < 3; ++i) check(bool(session.value->apply(steps[i])), "Clock session step rejected");
    const auto before = session.value->output();
    check(has(session.value->apply(kumihimo::ReplayTick{40ms}).diagnostics, "event_order", "/steps/3/time") &&
              session.value->output() == before && !session.value->closed(),
          "A backwards tick changed the clock session");
    for (std::size_t i = 3; i < steps.size(); ++i)
        check(bool(session.value->apply(steps[i])), "Clock session step rejected");
    check(session.value->output() == clock && play(session.value->recording()) == clock,
          "Clock session differs from playback");

    // A moving fill whose evaluated time overflows rejects the tick at its step without changing the session.
    auto overflow = animated(kumihimo::ReplayAnimation::clock);
    overflow.steps.clear();
    overflow.styles[0].background_procedural->time_rate = std::numeric_limits<float>::max();
    auto bounded = kumihimo::ReplaySession::open(overflow, text);
    check(bool(bounded), "Overflowing session failed to open at time 0");
    const auto initial = bounded.value->output();
    check(has(bounded.value->apply(kumihimo::ReplayTick{10s}).diagnostics, "time_overflow",
              "/steps/0/nodes/0/background_procedural/time") &&
              bounded.value->output() == initial && !bounded.value->closed(),
          "An overflowing tick was accepted or changed the session");

    auto unknown = animated(kumihimo::ReplayAnimation::clock);
    unknown.environment.animation = static_cast<kumihimo::ReplayAnimation>(7);
    check(has(play_invalid(unknown).diagnostics, "unknown_value", "/environment/animation"),
          "Unknown animation declarations must reject the recording");
}

} // namespace

int main() {
    try {
        playback_observes_geometry_paint_and_actions();
        compatible_pointer_policy_replays_replacements();
        scale_and_time_settle_without_changing_logical_interaction();
        animation_clock_paints_recorded_time();
        geometry_animation_moves_the_input_snapshot();
        layout_transition_moves_the_input_snapshot();
        scroll_steps_relayout_before_clicks();
        logical_commands_match_clicks_and_semantics();
        reveal_policy_scrolls_focus_into_view();
        reload_reveals_recovered_focus();
        reload_offsets_keep_requested_scroll();
        compatible_capture_observes_only_settled_reveal();
        resize_keeps_visible_focus_in_view();
        semantic_action_steps_match_clicks();
        press_policy_focuses_without_reveal();
        text_editing_is_shown_again();
        session_steps_match_playback();
        rejected_reload_preserves_requested_scroll();
        session_consumer_rejects_stale_targets();
        comparison_locates_differences();
        invalid_recordings_are_located_without_output();
        std::cout
            << "Replay playback, command, focus policy, target, session, semantic, comparison, and rejection checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
