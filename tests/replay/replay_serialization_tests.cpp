#include <kumihimo/replay/replay_serialization.hpp>
#include <map>
#include "../../src/detail/sha256.hpp"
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
    result.properties["focusable"] = true;
    result.events["activate"] = std::move(action);
    result.children.push_back(std::move(label));
    return result;
}

kumihimo::UiDocument menu(std::vector<kumihimo::UiNode> buttons) {
    kumihimo::UiDocument document;
    document.root.id = "menu";
    document.root.children = std::move(buttons);
    return document;
}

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

// Every step kind, target form, enumeration, and non-numeric style keyword.
kumihimo::ReplayRecording every_step() {
    auto result = recording();
    result.policy = {true, true};
    result.environment = {
        2.5f, "ja-JP", {kumihimo::ReplayText::Kind::font_profile, "menu fonts/日本語", std::string(64, 'a')}};
    result.document.extensions["path-finder:editor"] = kumihimo::JsonValue{std::string("kept")};
    auto& style = result.styles[2];
    style.display = kumihimo::Display::none;
    style.direction = kumihimo::FlexDirection::row;
    style.justify = kumihimo::Justify::space_between;
    style.overflow = kumihimo::Overflow::scroll;
    style.width = kumihimo::Dimension::points(0.1f);
    style.max_height = 48;
    style.margin = {1, 2, 3, 4};
    style.border = {0.5f, 0, 0.25f, 0};
    style.grow = 1;
    style.shrink = 1.0f / 3;
    style.visibility = kumihimo::Visibility::hidden;
    style.opacity = 0.7f;
    style.border_color = {1, 0, 0, 0.5f};
    style.corner_radius = 1e-30f;
    style.text = {{7}, 3.4e38f, 20.5f, 700};
    style.color = {0.1f, 0.2f, 0.3f, 1};
    const kumihimo::Modifiers keys{true, false, true, false};
    auto& steps = result.steps;
    steps.push_back(kumihimo::InputEvent{1us, kumihimo::PointerMove{{4}, {10.5f, -2}, keys}});
    steps.push_back(
        kumihimo::InputEvent{2us, kumihimo::PointerDown{{4}, {10, 20}, kumihimo::PointerButton::secondary, keys}});
    steps.push_back(kumihimo::InputEvent{3us, kumihimo::PointerUp{{4}, {10, 20}, kumihimo::PointerButton::middle, {}}});
    steps.push_back(kumihimo::InputEvent{4us, kumihimo::PointerCancel{{4294967295u}}});
    steps.push_back(kumihimo::InputEvent{5us, kumihimo::Scroll{{1, 2}, {0, -30}, keys}});
    steps.push_back(kumihimo::InputEvent{6us, kumihimo::Navigate{kumihimo::Direction::left, true}});
    steps.push_back(kumihimo::InputEvent{7us, kumihimo::Navigate{kumihimo::Direction::up, false, true}});
    steps.push_back(kumihimo::InputEvent{7us, kumihimo::FocusNext{}});
    steps.push_back(kumihimo::InputEvent{8us, kumihimo::FocusPrevious{}});
    steps.push_back(kumihimo::InputEvent{9us, kumihimo::Activate{}});
    steps.push_back(kumihimo::InputEvent{9007199254740991us, kumihimo::Cancel{}});
    steps.push_back(kumihimo::ReplayResize{{300, 160.25f}});
    steps.push_back(kumihimo::ReplayReload{menu({button("resume", "Resume", "start-game")}), menu_styles(1)});
    steps.push_back(kumihimo::ReplayFocus{kumihimo::AuthorIdTarget{"resume"}});
    steps.push_back(kumihimo::ReplayFocus{kumihimo::SemanticTarget{kumihimo::SemanticRole::text, "Resume"}});
    steps.push_back(kumihimo::ReplayFocus{kumihimo::PathTarget{{0, 0}}});
    steps.push_back(kumihimo::ReplayFocus{kumihimo::PathTarget{}});
    steps.push_back(kumihimo::ReplaySemanticAction{kumihimo::PointTarget{{5, 6}}, "cancel"});
    steps.push_back(kumihimo::ReplaySemanticAction{kumihimo::SemanticTarget{kumihimo::SemanticRole::button, "Resume"}});
    steps.push_back(kumihimo::ReplayScale{1.5f});
    steps.push_back(kumihimo::ReplayTick{9007199254740991us});
    return result;
}

std::string save(const kumihimo::ReplayRecording& recording) {
    auto saved = kumihimo::save_replay(recording);
    check(saved && saved.diagnostics.empty(), "Valid replay must save");
    return std::move(*saved.value);
}

kumihimo::ReplayRecording load(std::string_view json) {
    auto loaded = kumihimo::load_replay(json);
    check(loaded && loaded.diagnostics.empty(), "Valid replay JSON must load");
    return std::move(*loaded.value);
}

kumihimo::ReplayOutput play(const kumihimo::ReplayRecording& recording) {
    kumihimo::PlaceholderTextShaper text;
    auto result = kumihimo::play_replay(recording, text);
    check(result && result.diagnostics.empty(), "Valid replay rejected");
    return std::move(*result.value);
}

std::string changed(std::string json, std::string_view from, std::string_view to) {
    const auto at = json.find(from);
    check(at != std::string::npos, "Fixture text must contain the replaced fragment");
    return json.replace(at, from.size(), to);
}

void round_trip_preserves_every_field() {
    const auto original = every_step();
    const auto json = save(original);
    check(!json.empty() && json.back() == '\n' && json.find('\n') == json.size() - 1, "Canonical replay is one line");
    for (const auto* fragment :
         {"\"version\":1", "\"locale\":\"ja-JP\"", "\"scale\":2.5", "\"max_width\":\"none\"",
          "\"line_height\":\"normal\"", "\"width\":\"auto\"", "\"width\":0.1", "\"opacity\":0.7",
          "\"line_height\":20.5", "\"kind\":\"font_profile\"", "\"type\":\"pointer_cancel\"",
          "\"pointer\":4.294967295e+09", "\"timestamp\":9.007199254740991e+15", "\"children\":[]"})
        check(json.find(fragment) != std::string::npos, std::string("Canonical replay must contain ") + fragment);
    const auto loaded = load(json);
    check(loaded == original, "Load must restore every saved field exactly");
    check(save(loaded) == json, "Re-saving a loaded replay must be byte-stable");

    // Spelling is normalized; values are not.
    auto spelled = changed(json, "\"scale\":2.5", "\"scale\" : 25e-1");
    spelled = changed(spelled, "\"locale\":\"ja-JP\"", "\"locale\":\"ja\\u002dJP\"");
    check(load(spelled) == original && save(load(spelled)) == json,
          "Whitespace, escapes, and number notation normalize");

    auto placeholder = original;
    placeholder.environment.text = {};
    const auto plain = save(placeholder);
    check(plain.find("\"text\":{\"kind\":\"placeholder\"}") != std::string::npos, "Placeholder text has no identity");
    check(load(plain) == placeholder, "Placeholder text must round trip");
}

void loaded_recordings_replay_identically() {
    auto source = recording();
    source.policy.reveal_focus = true;
    source.environment.locale = "und";
    auto& steps = source.steps;
    steps.push_back(kumihimo::InputEvent{1us, kumihimo::FocusNext{}});
    steps.push_back(kumihimo::InputEvent{2us, kumihimo::Navigate{kumihimo::Direction::down}});
    steps.push_back(kumihimo::InputEvent{3us, kumihimo::Activate{}});
    steps.push_back(kumihimo::ReplayResize{{240, 100}});
    steps.push_back(kumihimo::InputEvent{4us, kumihimo::PointerDown{{1}, {100, 30}}});
    steps.push_back(kumihimo::InputEvent{5us, kumihimo::PointerUp{{1}, {100, 30}}});
    steps.push_back(kumihimo::ReplayFocus{kumihimo::AuthorIdTarget{"start"}});
    steps.push_back(kumihimo::ReplaySemanticAction{kumihimo::SemanticTarget{kumihimo::SemanticRole::button, "Quit"}});
    const auto expected = play(source);
    check(expected.actions.size() == 3, "Fixture must request command, pointer, and semantic actions");
    const auto restored = load(save(source));
    check(restored == source && play(restored) == expected, "A restored recording must reproduce playback");

    // A session's accepted steps serialize and replay to its observations.
    kumihimo::PlaceholderTextShaper text;
    auto session = kumihimo::ReplaySession::open(recording(), text);
    check(session && session.value->apply(kumihimo::InputEvent{1us, kumihimo::FocusNext{}}),
          "Session must accept steps");
    auto captured = session.value->capture();
    check(captured.value.has_value(), "Session must capture");
    auto quit = kumihimo::resolve_target(*captured.value, kumihimo::AuthorIdTarget{"quit"});
    check(quit && session.value->invoke(*quit.value), "Session must invoke by handle");
    const auto session_json = save(session.value->recording());
    check(session_json.find("\"kind\":\"id\",\"id\":\"quit\"") == std::string::npos &&
              session_json.find("{\"id\":\"quit\",\"kind\":\"id\"}") != std::string::npos,
          "Handle steps must be saved as author-ID targets with sorted keys");
    check(play(load(session_json)) == session.value->output(), "A saved session must replay its output");
}

void stack_styles_round_trip() {
    auto source = recording();
    source.styles[0].display = kumihimo::Display::stack;
    source.styles[1].stack_horizontal = kumihimo::Align::end;
    source.styles[1].stack_vertical = kumihimo::Align::start;
    source.styles[3].stack_horizontal = kumihimo::Align::center;
    source.styles[3].stack_vertical = kumihimo::Align::end;
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    source.steps.push_back(kumihimo::InputEvent{1us, kumihimo::FocusNext{}});
    source.steps.push_back(kumihimo::InputEvent{2us, kumihimo::Activate{}});
    const auto json = save(source);
    check(load(json) == source && save(load(json)) == json,
          "Stack display and each child's placement must survive initial/reload round trips");
    const auto original = play(source);
    check(kumihimo::compare_replay(original, play(load(json))).empty(),
          "Restored Stack playback must reproduce layout, paint, semantics and actions");
    auto invalid = kumihimo::load_replay(changed(json, "\"stack_horizontal\":\"end\"", "\"stack_horizontal\":\"bad\""));
    check(!invalid && has(invalid.diagnostics, "unknown_value", "/steps/0/styles/1/stack_horizontal"),
          "Unknown encoded Stack placement must report its field");
    const auto legacy = save(recording());
    check(legacy.find("stack_horizontal") == std::string::npos && legacy.find("stack_vertical") == std::string::npos &&
              load(legacy) == recording(),
          "Legacy recordings must retain their default placement and canonical encoding");
    auto host = source;
    host.version = kumihimo::replay_host_version;
    check(load(save(host)) == host, "Stack placement must also survive the host-state recording version");
}

void grid_styles_round_trip() {
    auto source = recording();
    auto& grid = source.styles[0];
    grid.display = kumihimo::Display::grid;
    grid.grid_columns = {kumihimo::GridTrack::points(50), kumihimo::GridTrack::fraction(2, 20, 140)};
    grid.grid_rows = {kumihimo::GridTrack{}, kumihimo::GridTrack::fraction()};
    grid.grid_auto_rows = kumihimo::GridTrack::points(12);
    grid.grid_auto_columns = kumihimo::GridTrack::points(30);
    grid.grid_auto_flow = kumihimo::GridAutoFlow::dense;
    grid.column_gap = 6;
    grid.row_gap = 4;
    source.styles[2].grid_fill_columns = kumihimo::GridTrack::fraction(1, 40);
    source.styles[1].grid_column = std::uint16_t{1};
    source.styles[1].grid_row = std::uint16_t{0};
    source.styles[1].grid_horizontal = kumihimo::Align::end;
    source.styles[1].grid_vertical = kumihimo::Align::center;
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    source.steps.push_back(kumihimo::ReplayResize{{160, 100}});
    source.steps.push_back(kumihimo::InputEvent{1us, kumihimo::FocusNext{}});
    source.steps.push_back(kumihimo::InputEvent{2us, kumihimo::Activate{}});
    const auto json = save(source);
    check(load(json) == source && save(load(json)) == json,
          "Grid tracks, limits, gaps and alignment must round-trip in initial/reloaded views");
    check(kumihimo::compare_replay(play(source), play(load(json))).empty(),
          "Restored Grid must preserve geometry, paint, semantics and actions after resizing");
    auto invalid = kumihimo::load_replay(changed(json, "\"kind\":\"fraction\"", "\"kind\":\"bad\""));
    check(!invalid && has(invalid.diagnostics, "unknown_value", "/steps/0/styles/0/grid_columns/1/kind"),
          "Unknown Grid track kinds must locate their encoded field");
    check(json.find("\"grid_auto_rows\":{\"kind\":\"points\"") != std::string::npos &&
              json.find("\"grid_column\":1") != std::string::npos && json.find("\"grid_row\":0") != std::string::npos &&
              json.find("\"grid_fill_columns\":{\"kind\":\"fraction\"") != std::string::npos &&
              json.find("\"grid_auto_columns\":{\"kind\":\"points\"") != std::string::npos &&
              json.find("\"grid_auto_flow\":\"dense\"") != std::string::npos,
          "Implicit tracks, dense flow and explicit cells must encode as tracks, a name and indices");
    invalid = kumihimo::load_replay(changed(json, "\"grid_auto_flow\":\"dense\"", "\"grid_auto_flow\":\"tight\""));
    check(!invalid && has(invalid.diagnostics, "unknown_value", "/steps/0/styles/0/grid_auto_flow"),
          "An unknown Grid auto flow must report its field");
    invalid = kumihimo::load_replay(changed(json, "\"grid_column\":1", "\"grid_column\":-1"));
    check(!invalid && has(invalid.diagnostics, "schema_type", "/steps/0/styles/1/grid_column"),
          "A negative Grid index must report its field");
    invalid = kumihimo::load_replay(changed(json, "\"column_gap\":6", "\"column_gap\":-1"));
    check(!invalid && has(invalid.diagnostics, "out_of_range", "/steps/0/styles/0/column_gap"),
          "Malformed Grid gaps must fail before playback");
    source.version = kumihimo::replay_host_version;
    check(load(save(source)) == source, "Grid must round-trip under host-state replay v2");
    const auto legacy = save(recording());
    check(legacy.find("grid_") == std::string::npos && legacy.find("column_gap") == std::string::npos &&
              load(legacy) == recording(),
          "Default Grid fields must not change legacy canonical recordings");
}

void width_layouts_round_trip() {
    auto source = recording();
    auto& root = source.styles[0];
    root.direction = kumihimo::FlexDirection::row;
    root.width_layouts = {{.below = 100, .direction = kumihimo::FlexDirection::column, .gap = 4.f},
                          {.at_least = 300, .grid_fill_columns = std::optional<kumihimo::GridTrack>{}}};
    source.steps.push_back(kumihimo::ReplayResize{{80, 100}});
    const auto json = save(source);
    check(load(json) == source && save(load(json)) == json, "Width layouts must round-trip");
    check(kumihimo::compare_replay(play(source), play(load(json))).empty(),
          "Restored width layouts must rearrange the resized view the same way");
    check(json.find("\"width_layouts\":[{\"at_least\":0,\"below\":100,\"direction\":\"column\",\"gap\":4},"
                    "{\"at_least\":300,\"below\":\"none\",\"grid_fill_columns\":null}]") != std::string::npos,
          "Width layouts must encode their range and only the fields they declare");
    auto invalid = kumihimo::load_replay(changed(json, "\"below\":100", "\"below\":-1"));
    check(!invalid && has(invalid.diagnostics, "out_of_range", "/styles/0/width_layouts/0/below"),
          "An empty width range must report its end");
    invalid = kumihimo::load_replay(changed(json, "\"gap\":4}", "\"margin\":4}"));
    check(!invalid && has(invalid.diagnostics, "unknown_field", "/styles/0/width_layouts/0/margin"),
          "A width layout must reject fields that could change the box's own size");
    check(save(recording()).find("width_layouts") == std::string::npos,
          "No width layouts must leave canonical recordings unchanged");
}

void span_and_absolute_styles_round_trip() {
    auto source = recording();
    auto& grid = source.styles[0];
    grid.display = kumihimo::Display::grid;
    grid.grid_columns = {kumihimo::GridTrack::fraction(), kumihimo::GridTrack::fraction()};
    grid.grid_rows = {kumihimo::GridTrack{}};
    grid.column_gap = 6;
    source.styles[1].grid_column_span = 2;
    source.styles[1].grid_row_span = 1;
    auto& chip = source.styles[3];
    chip.position = kumihimo::Position::absolute;
    chip.top = -2.5f;
    chip.right = 4.f;
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    source.steps.push_back(kumihimo::ReplayResize{{160, 100}});
    source.steps.push_back(kumihimo::InputEvent{1us, kumihimo::FocusNext{}});
    source.steps.push_back(kumihimo::InputEvent{2us, kumihimo::Activate{}});
    const auto json = save(source);
    check(load(json) == source && save(load(json)) == json,
          "Grid spans, absolute position and declared offsets must round-trip; automatic offsets stay omitted");
    check(kumihimo::compare_replay(play(source), play(load(json))).empty(),
          "Restored spans and absolute placement must preserve geometry, paint, semantics and actions");
    auto invalid = kumihimo::load_replay(changed(json, "\"grid_column_span\":2", "\"grid_column_span\":0"));
    check(!invalid && has(invalid.diagnostics, "out_of_range", "/steps/0/styles/1/grid_column_span"),
          "Encoded spans must stay within 1..256");
    invalid = kumihimo::load_replay(changed(json, "\"position\":\"absolute\"", "\"position\":\"fixed\""));
    check(!invalid && has(invalid.diagnostics, "unknown_value", "/steps/0/styles/3/position"),
          "Unknown encoded positions must report their field");
    invalid = kumihimo::load_replay(changed(json, "\"right\":4", "\"right\":\"auto\""));
    check(!invalid && !invalid.diagnostics.empty() && invalid.diagnostics.front().path == "/steps/0/styles/3/right",
          "Offsets must be numbers; automatic offsets are encoded by omission");
    source.version = kumihimo::replay_host_version;
    check(load(save(source)) == source, "Spans and absolute placement must round-trip under host-state replay v2");
    auto held = source;
    held.styles[2].position = kumihimo::Position::sticky;
    held.styles[2].top = 0.f;
    held.styles[0].positioned = true;
    held.styles[3].containing = kumihimo::Containing::positioned;
    const auto sticky = save(held);
    check(sticky.find("\"position\":\"sticky\"") != std::string::npos &&
              sticky.find("\"containing\":\"positioned\"") != std::string::npos &&
              sticky.find("\"positioned\":true") != std::string::npos && load(sticky) == held,
          "Sticky position, containing and positioned must encode and round-trip");
    check(kumihimo::compare_replay(play(held), play(load(sticky))).empty(),
          "Restored positioned placement must preserve geometry, paint, semantics and actions");
    const auto legacy = save(recording());
    check(legacy.find("_span") == std::string::npos && legacy.find("position") == std::string::npos &&
              load(legacy) == recording(),
          "Default span and position fields must not change legacy canonical recordings");
}

void wrap_styles_round_trip() {
    auto source = recording();
    auto& row = source.styles[0];
    row.direction = kumihimo::FlexDirection::row;
    row.flex_wrap = kumihimo::FlexWrap::wrap_reverse;
    row.align_content = kumihimo::AlignContent::space_between;
    row.gap = 4;
    row.align_self = kumihimo::AlignSelf::center;
    row.align = kumihimo::Align::baseline;
    row.width = kumihimo::Dimension::percent(62.5f);
    row.aspect_ratio = 2.5f;
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    source.steps.push_back(kumihimo::ReplayResize{{60, 100}});
    source.steps.push_back(kumihimo::InputEvent{1us, kumihimo::FocusNext{}});
    source.steps.push_back(kumihimo::InputEvent{2us, kumihimo::Activate{}});
    check(save(source).find("{\"timestamp\":2,\"type\":\"activate\"}") != std::string::npos,
          "An Activate without modifiers must keep its bytes");
    source.steps.push_back(kumihimo::InputEvent{3us, kumihimo::Activate{{.shift = true}}});
    const auto json = save(source);
    check(load(json) == source && save(load(json)) == json, "Flex wrapping must round-trip in initial/reloaded views");
    check(kumihimo::compare_replay(play(source), play(load(json))).empty(),
          "Restored wrapping must preserve geometry, paint, semantics and actions after resizing");
    check(json.find("\"align_content\":\"space_between\"") != std::string::npos, "Line packing must encode by name");
    const auto invalid =
        kumihimo::load_replay(changed(json, "\"flex_wrap\":\"wrap_reverse\"", "\"flex_wrap\":\"reverse\""));
    check(!invalid && has(invalid.diagnostics, "unknown_value", "/steps/0/styles/0/flex_wrap"),
          "Unknown encoded wrap values must report their field");
    const auto unaligned =
        kumihimo::load_replay(changed(json, "\"align_self\":\"center\"", "\"align_self\":\"middle\""));
    check(!unaligned && has(unaligned.diagnostics, "unknown_value", "/steps/0/styles/0/align_self"),
          "Unknown encoded align_self values must report their field");
    check(json.find("\"align\":\"baseline\"") != std::string::npos, "Baseline alignment must encode by name");
    const auto cell =
        kumihimo::load_replay(changed(json, "\"flex_wrap\":\"wrap_reverse\"", "\"stack_vertical\":\"baseline\""));
    check(!cell && has(cell.diagnostics, "unknown_value", "/steps/0/styles/0/stack_vertical"),
          "Stack and Grid child alignment must reject an encoded baseline");
    check(json.find("\"width\":\"62.5%\"") != std::string::npos, "A percentage must encode as \"<number>%\"");
    auto sized = source;
    sized.styles[0].width = kumihimo::Dimension::fit_content();
    sized.styles[0].height = kumihimo::Dimension::min_content();
    sized.styles[1].width = kumihimo::Dimension::max_content();
    const auto intrinsic = save(sized);
    check(intrinsic.find("\"width\":\"fit_content\"") != std::string::npos &&
              intrinsic.find("\"height\":\"min_content\"") != std::string::npos &&
              intrinsic.find("\"width\":\"max_content\"") != std::string::npos && load(intrinsic) == sized &&
              kumihimo::compare_replay(play(sized), play(load(intrinsic))).empty(),
          "Intrinsic sizes must encode by keyword and replay identically");
    const auto unknown = kumihimo::load_replay(changed(intrinsic, "\"fit_content\"", "\"fit\""));
    check(!unknown && has(unknown.diagnostics, "unknown_value", "/styles/0/width"),
          "An unknown size keyword must report its field");
    check(json.find("\"aspect_ratio\":2.5") != std::string::npos, "An aspect ratio must encode as a number");
    const auto unratioed = kumihimo::load_replay(changed(json, "\"aspect_ratio\":2.5", "\"aspect_ratio\":\"wide\""));
    check(!unratioed && has(unratioed.diagnostics, "schema_type", "/steps/0/styles/0/aspect_ratio"),
          "A malformed aspect ratio must report its field");
    const auto unsized = kumihimo::load_replay(changed(json, "\"width\":\"62.5%\"", "\"width\":\"half%\""));
    check(!unsized && has(unsized.diagnostics, "unknown_value", "/steps/0/styles/0/width"),
          "A malformed percentage must report its field");
    source.version = kumihimo::replay_host_version;
    check(load(save(source)) == source, "Flex wrapping must round-trip under host-state replay v2");
    const auto legacy = save(recording());
    check(legacy.find("flex_wrap") == std::string::npos && legacy.find("align_self") == std::string::npos &&
              legacy.find("aspect_ratio") == std::string::npos && load(legacy) == recording(),
          "The default no_wrap, automatic align_self and absent aspect ratio must not change legacy canonical "
          "recordings");
}

// A reload's requested offsets round-trip sorted by author ID, an empty set stays distinct from none, and a reload
// without them keeps the legacy encoding.
void reload_offsets_round_trip() {
    using Offsets = std::map<std::string, kumihimo::Point, std::less<>>;
    auto source = recording();
    auto reload = kumihimo::ReplayReload{source.document, source.styles};
    reload.offsets = Offsets{{"start", {0, 2.5f}}, {"menu", {1, 3}}};
    auto none = kumihimo::ReplayReload{source.document, source.styles};
    none.offsets.emplace();
    source.steps = {reload, none};
    const auto json = save(source);
    check(load(json) == source && save(load(json)) == json, "Reload offsets must round-trip");
    check(json.find("\"offsets\":[{\"id\":\"menu\",\"offset\":{\"x\":1,\"y\":3}},{\"id\":\"start\"") !=
                  std::string::npos &&
              json.find("\"offsets\":[]") != std::string::npos,
          "Offsets must save sorted by author ID, and an empty set must stay present");
    const auto legacy = save(recording());
    check(legacy.find("offsets") == std::string::npos, "A reload without offsets must keep its legacy encoding");

    const auto duplicate = kumihimo::load_replay(changed(json, "{\"id\":\"start\"", "{\"id\":\"menu\""));
    check(!duplicate && has(duplicate.diagnostics, "duplicate_value", "/steps/0/offsets/1/id"),
          "A repeated offset ID must be rejected");
    const auto unknown = kumihimo::load_replay(changed(json, "{\"id\":\"menu\",", "{\"id\":\"menu\",\"z\":1,"));
    check(!unknown && has(unknown.diagnostics, "unknown_field", "/steps/0/offsets/0/z"),
          "An unknown offset field must be rejected");
    auto invalid = source;
    std::get<kumihimo::ReplayReload>(invalid.steps[0]).offsets = Offsets{{"", {0, 0}}};
    check(has(kumihimo::save_replay(invalid).diagnostics, "invalid_identifier", "/steps/0/offsets/0/id"),
          "Saving must reject an empty offset ID");
    std::get<kumihimo::ReplayReload>(invalid.steps[0]).offsets =
        Offsets{{"menu", {0, std::numeric_limits<float>::infinity()}}};
    check(!kumihimo::save_replay(invalid), "Saving must reject an offset that is not finite");

    source.version = kumihimo::replay_host_version;
    source.environment.host = {{"menu-state", "menu"}};
    source.steps = {kumihimo::ReplayHostUpdate{{"menu-state", "menu", 1, kumihimo::ReplayReadiness::loading}, reload}};
    check(load(save(source)) == source, "A host update's view must carry its offsets under replay v2");
}

// Editing state round-trips as a step and with a replacement view, writing only what is not the default.
void text_editing_round_trips() {
    using namespace std::chrono_literals;
    auto source = recording();
    kumihimo::ReplayTextEditing full{.node = "start-label", .caret = 3, .begin = 1, .end = 3, .composing = true};
    full.clauses = {{1, 2, true}, {2, 3}};
    full.caret_color = {1, 0, 0, 1};
    full.range_color = {0, 1, 0, .5f};
    full.blink = {5us, 530'000us, 5'000'000us};
    auto reload = kumihimo::ReplayReload{source.document, source.styles};
    reload.text_editing = full;
    source.steps = {kumihimo::ReplayEditing{kumihimo::ReplayTextEditing{.node = "start-label"}},
                    kumihimo::ReplayEditing{}, kumihimo::ReplayEditing{full}, reload};
    const auto json = save(source);
    check(load(json) == source && save(load(json)) == json, "Editing state must round-trip");
    check(json.find("{\"text_editing\":{\"caret\":0,\"node\":\"start-label\"},\"type\":\"text_editing\"},"
                    "{\"type\":\"text_editing\"}") != std::string::npos,
          "Defaults must be omitted");
    check(save(recording()).find("text_editing") == std::string::npos, "Other recordings must keep their bytes");

    const auto unknown = kumihimo::load_replay(changed(json, "{\"caret\":0,", "{\"caret\":0,\"text\":\"a\","));
    check(!unknown && has(unknown.diagnostics, "unknown_field", "/steps/0/text_editing/text"),
          "An unknown editing field must be rejected");
    check(json.find("\"clauses\":[{\"begin\":1,\"end\":2,\"target\":true},{\"begin\":2,\"end\":3}]") !=
              std::string::npos,
          "Clauses must be written in order, with the target marked");
    auto divided = source;
    std::get<kumihimo::ReplayEditing>(divided.steps[2]).text_editing->clauses = {{1, 2}};
    check(has(kumihimo::save_replay(divided).diagnostics, "invalid_clauses", "/steps/2/text_editing/clauses"),
          "Clauses that do not divide the preedit must be rejected");
    auto invalid = source;
    auto& wrong = *std::get<kumihimo::ReplayReload>(invalid.steps[3]).text_editing;
    wrong.node.clear();
    wrong.caret_color->a = 2;
    wrong.blink->interval = 0us;
    const auto refused = kumihimo::save_replay(invalid).diagnostics;
    check(has(refused, "invalid_identifier", "/steps/3/text_editing/node") &&
              has(refused, "out_of_range", "/steps/3/text_editing/caret_color/a") &&
              has(refused, "out_of_range", "/steps/3/text_editing/blink/interval"),
          "Saving must locate invalid editing state");

    source.version = kumihimo::replay_host_version;
    source.environment.host = {{"menu-state", "menu"}};
    source.steps = {kumihimo::ReplayHostUpdate{{"menu-state", "menu", 1, kumihimo::ReplayReadiness::loading}, reload}};
    check(load(save(source)) == source, "A host update's view must carry its editing state");
}

// A view's control arguments round-trip, initially and with each replacement, and playback reports the arguments
// each activate request carried, as a runtime requested the command with them.
void command_arguments_round_trip() {
    using kumihimo::CommandArguments;
    auto source = recording();
    source.arguments = {{"start", CommandArguments{{"level", 2.5}, {"fast", true}, {"name", std::string("日本")}}},
                        {"quit", CommandArguments{{"item", kumihimo::CommandObjectId{"save-1"}},
                                                  {"moves", kumihimo::CommandList{{kumihimo::CommandRecord{
                                                                {{"to", 1.0}, {"tags", kumihimo::CommandList{}}}}}}}}}};
    auto reload = kumihimo::ReplayReload{source.document, source.styles};
    reload.arguments = {{"start", CommandArguments{{"level", 3.0}}}};
    source.steps = {kumihimo::ReplaySemanticAction{kumihimo::AuthorIdTarget{"start"}},
                    kumihimo::ReplaySemanticAction{kumihimo::AuthorIdTarget{"quit"}}, reload,
                    kumihimo::ReplaySemanticAction{kumihimo::AuthorIdTarget{"start"}},
                    kumihimo::ReplaySemanticAction{kumihimo::AuthorIdTarget{"quit"}}};
    const auto json = save(source);
    check(load(json) == source && save(load(json)) == json, "Recorded arguments must round-trip");
    check(json.find("\"arguments\":[{\"id\":\"quit\",\"values\":{\"item\":{\"object_id\":\"save-1\"},\"moves\":[{"
                    "\"record\":{\"tags\":[],\"to\":1}}]}},{\"id\":\"start\"") != std::string::npos,
          "Arguments must save sorted by author ID, with object IDs and records tagged and lists as arrays");
    check(save(recording()).find("arguments") == std::string::npos,
          "A recording without arguments must keep its legacy encoding");
    const auto output = play(load(json));
    check(output.actions.size() == 4, "Every activation must be reported");
    check(output.actions[0].action == "start-game" && output.actions[0].arguments == source.arguments.at("start") &&
              output.actions[1].arguments == source.arguments.at("quit"),
          "An action must carry the arguments its view declares for its owner");
    check(output.actions[2].arguments == reload.arguments.at("start") && output.actions[3].arguments.empty(),
          "A replacement's arguments must replace the earlier view's, including for controls it declares none for");
    auto other = output;
    other.actions[0].arguments = {{"level", 1.0}};
    const auto differences = kumihimo::compare_replay(output, other);
    check(has(differences, "replay_mismatch", "/actions/0") &&
              differences.front().message.find("level: 2.5") != std::string::npos,
          "Comparison must report an action whose arguments differ, naming them");

    const auto duplicate = kumihimo::load_replay(changed(json, "{\"id\":\"start\"", "{\"id\":\"quit\""));
    check(!duplicate && has(duplicate.diagnostics, "duplicate_value", "/arguments/1/id"),
          "A control's arguments must be recorded once");
    const auto wrong = kumihimo::load_replay(changed(json, "\"level\":2.5", "\"level\":null"));
    check(!wrong && has(wrong.diagnostics, "schema_type", "/arguments/1/values/level"),
          "A value other than a bool, number, string, object ID, list or record must be rejected");
    const auto field = kumihimo::load_replay(changed(json, "\"record\":{", "\"record\":{\"bad\":null,"));
    check(!field && has(field.diagnostics, "schema_type", "/arguments/0/values/moves/0/record/bad"),
          "A record's field must be located inside it");
    auto invalid = source;
    invalid.arguments["start"]["level"] = std::numeric_limits<double>::quiet_NaN();
    check(has(kumihimo::save_replay(invalid).diagnostics, "invalid_number", "/arguments/1/values/level"),
          "Saving must reject a number that is not finite");
    invalid = source;
    invalid.arguments["quit"]["moves"] =
        kumihimo::CommandList{{kumihimo::CommandRecord{{{"to", std::numeric_limits<double>::infinity()}}}}};
    check(has(kumihimo::save_replay(invalid).diagnostics, "invalid_number", "/arguments/0/values/moves/0/record/to"),
          "Saving must locate a number that is not finite inside a list's record");
    invalid = source;
    std::get<kumihimo::ReplayReload>(invalid.steps[2]).arguments = {{"", {}}};
    check(has(kumihimo::save_replay(invalid).diagnostics, "invalid_identifier", "/steps/2/arguments/0/id"),
          "Saving must reject an empty author ID");

    source.version = kumihimo::replay_host_version;
    source.environment.host = {{"menu-state", "menu"}};
    source.steps = {kumihimo::ReplayHostUpdate{{"menu-state", "menu", 1, kumihimo::ReplayReadiness::loading}, reload}};
    check(load(save(source)) == source, "A host update's view must carry its arguments under replay v2");
}

void z_index_styles_round_trip() {
    auto source = recording();
    source.styles[0].display = kumihimo::Display::stack;
    source.styles[1].z_index = 2;
    source.styles[3].z_index = std::numeric_limits<std::int32_t>::min();
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    source.steps.push_back(kumihimo::ReplayResize{{60, 100}});
    source.steps.push_back(kumihimo::InputEvent{1us, kumihimo::FocusNext{}});
    source.steps.push_back(kumihimo::InputEvent{2us, kumihimo::Activate{}});
    const auto json = save(source);
    check(load(json) == source && save(load(json)) == json, "z_index must round-trip in initial/reloaded views");
    check(kumihimo::compare_replay(play(source), play(load(json))).empty(),
          "Restored z_index must preserve geometry, paint, semantics and actions after resizing");
    auto invalid = kumihimo::load_replay(changed(json, "\"z_index\":2", "\"z_index\":2.5"));
    check(!invalid && has(invalid.diagnostics, "schema_type", "/steps/0/styles/1/z_index"),
          "Encoded z_index values must be integers");
    invalid = kumihimo::load_replay(changed(json, "\"z_index\":2", "\"z_index\":2147483648"));
    check(!invalid && has(invalid.diagnostics, "schema_type", "/steps/0/styles/1/z_index"),
          "Encoded z_index values must fit a signed 32-bit integer");
    source.version = kumihimo::replay_host_version;
    check(load(save(source)) == source, "z_index must round-trip under host-state replay v2");
    const auto legacy = save(recording());
    check(legacy.find("z_index") == std::string::npos && load(legacy) == recording(),
          "The default z_index must not change legacy canonical recordings");
}

void composition_styles_round_trip() {
    auto source = recording();
    source.styles[1].composition = kumihimo::Composition::layer;
    source.styles[1].opacity = .5f;
    source.styles[1].backdrop_blur = 3.f;
    source.styles[1].clip_shape = kumihimo::ClipShape::background;
    source.styles[1].text_overflow = kumihimo::TextOverflow::ellipsis;
    source.styles[1].text.letter_spacing = -.5f;
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    std::get<kumihimo::ReplayReload>(source.steps.back()).styles[1].backdrop_blur = 7.5f;
    source.steps.push_back(kumihimo::InputEvent{1us, kumihimo::FocusNext{}});
    const auto json = save(source);
    check(json.find("\"composition\":\"layer\"") != std::string::npos &&
              json.find("\"backdrop_blur\":7.5") != std::string::npos && load(json) == source &&
              save(load(json)) == json,
          "Layer composition must round-trip in initial/reloaded views");
    check(kumihimo::compare_replay(play(source), play(load(json))).empty(),
          "Restored composition must preserve paint, semantics and actions");
    const auto invalid =
        kumihimo::load_replay(changed(json, "\"composition\":\"layer\"", "\"composition\":\"isolated\""));
    check(!invalid && has(invalid.diagnostics, "unknown_value", "/steps/0/styles/1/composition"),
          "Unknown encoded composition values must report their field");
    const auto invalid_blur = kumihimo::load_replay(changed(json, "\"backdrop_blur\":7.5", "\"backdrop_blur\":-1"));
    check(!invalid_blur && has(invalid_blur.diagnostics, "out_of_range", "/steps/0/styles/1/backdrop_blur"),
          "Invalid encoded blur radii must report their field");
    check(json.find("\"clip_shape\":\"background\"") != std::string::npos, "Clip shapes are recorded by name");
    const auto invalid_clip =
        kumihimo::load_replay(changed(json, "\"clip_shape\":\"background\"", "\"clip_shape\":\"ellipse\""));
    check(!invalid_clip && has(invalid_clip.diagnostics, "unknown_value", "/steps/0/styles/1/clip_shape"),
          "Unknown encoded clip shapes must report their field");
    const auto invalid_cut =
        kumihimo::load_replay(changed(json, "\"text_overflow\":\"ellipsis\"", "\"text_overflow\":\"fade\""));
    check(!invalid_cut && has(invalid_cut.diagnostics, "unknown_value", "/steps/0/styles/1/text_overflow"),
          "Unknown encoded text overflows must report their field");
    const auto invalid_spacing =
        kumihimo::load_replay(changed(json, "\"letter_spacing\":-0.5", "\"letter_spacing\":\"wide\""));
    check(!invalid_spacing && has(invalid_spacing.diagnostics, "schema_type", "/steps/0/styles/1/text/letter_spacing"),
          "Encoded letter spacing must be a number");
    source.version = kumihimo::replay_host_version;
    check(load(save(source)) == source, "Composition must round-trip under host-state replay v2");
    const auto legacy = save(recording());
    check(legacy.find("composition") == std::string::npos && legacy.find("backdrop_blur") == std::string::npos &&
              legacy.find("clip_shape") == std::string::npos && legacy.find("text_overflow") == std::string::npos &&
              legacy.find("letter_spacing") == std::string::npos && load(legacy) == recording(),
          "Default composition and blur must preserve legacy canonical recordings");
}

void gradient_styles_round_trip() {
    auto source = recording();
    source.styles[0].background_gradient =
        kumihimo::LinearGradient{{.25f, 0}, {.75f, 1}, {1, 0, 0, 0}, {0, 0, 1, .75f}};
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    source.steps.push_back(kumihimo::ReplayResize{{160, 100}});
    const auto json = save(source);
    check(load(json) == source && save(load(json)) == json,
          "Gradient endpoints and colors must survive initial and reloaded style encoding");
    check(kumihimo::compare_replay(play(source), play(load(json))).empty(),
          "Gradient replay must reproduce ordinary geometry, paint and semantics after resize");
    const auto invalid = kumihimo::load_replay(changed(json, "\"x\":0.75", "\"x\":2"));
    check(!invalid && has(invalid.diagnostics, "out_of_range", "/steps/0/styles/0/background_gradient/end/x"),
          "Invalid encoded gradient must fail with its located field before playback");
    source.version = kumihimo::replay_host_version;
    check(load(save(source)) == source, "Gradient styles must also round-trip in host-state replay v2");
    check(json.find("\"stops\"") == std::string::npos, "Shorthand gradients must retain their canonical encoding");
    std::get<kumihimo::LinearGradient>(*source.styles[0].background_gradient).stops = {
        {.1f, {1, 0, 0, 0}}, {.5f, {0, 1, 0, .5f}}, {.5f, {0, 0, 1, .75f}}, {.9f, {1, 1, 1, 1}}};
    source.steps[0] = kumihimo::ReplayReload{source.document, source.styles};
    for (const auto version : {kumihimo::replay_version, kumihimo::replay_host_version}) {
        source.version = version;
        const auto multi = save(source);
        check(load(multi) == source && save(load(multi)) == multi &&
                  kumihimo::compare_replay(play(source), play(load(multi))).empty(),
              "Explicit stop order, offsets and alpha must round-trip in initial/reloaded styles in v1 and v2");
        auto rejected = kumihimo::load_replay(changed(multi, "\"offset\":0.5", "\"offset\":-1"));
        check(!rejected &&
                  has(rejected.diagnostics, "out_of_range", "/steps/0/styles/0/background_gradient/stops/1/offset"),
              "Malformed stop offsets must reject before playback with a located path");
        rejected = kumihimo::load_replay(changed(multi, "\"offset\":0.5", "\"offset\":0"));
        check(!rejected && has(rejected.diagnostics, "invalid_gradient_stops",
                               "/steps/0/styles/0/background_gradient/stops/1/offset"),
              "Replay must reject unsorted stops, not normalize their order");
        rejected = kumihimo::load_replay(changed(multi, "\"offset\":0.5", "\"unknown\":0.5"));
        check(!rejected &&
                  has(rejected.diagnostics, "unknown_field", "/steps/0/styles/0/background_gradient/stops/1/unknown"),
              "Stop schema must reject unknown fields");
    }
    const auto legacy = save(recording());
    check(legacy.find("background_gradient") == std::string::npos && load(legacy) == recording(),
          "Absent gradients must not change legacy canonical recording bytes");
    source.styles[0].background_gradient = kumihimo::RadialGradient{
        .center = {.25f, .75f},
        .radius = {.8f, 1.25f},
        .stops = {{.1f, {1, 0, 0, 0}}, {.5f, {0, 1, 0, .5f}}, {.5f, {0, 0, 1, .75f}}, {.9f, {1, 1, 1, 1}}}};
    source.steps[0] = kumihimo::ReplayReload{source.document, source.styles};
    for (const auto version : {kumihimo::replay_version, kumihimo::replay_host_version}) {
        source.version = version;
        const auto radial = save(source);
        check(load(radial) == source && save(load(radial)) == radial &&
                  kumihimo::compare_replay(play(source), play(load(radial))).empty(),
              "Radial geometry, stops and rendered observations must round-trip in initial/reloaded views in v1/v2");
        auto rejected = kumihimo::load_replay(changed(radial, "\"kind\":\"radial\"", "\"kind\":\"sweep\""));
        check(!rejected && has(rejected.diagnostics, "unknown_value", "/steps/0/styles/0/background_gradient/kind"),
              "Unknown gradient kinds must reject explicitly");
        rejected = kumihimo::load_replay(changed(radial, "\"radius\":", "\"start\":"));
        check(!rejected && has(rejected.diagnostics, "unknown_field", "/steps/0/styles/0/background_gradient/start"),
              "Radial encoding must reject linear geometry rather than ignore it");
        rejected = kumihimo::load_replay(changed(radial, "\"height\":1.25", "\"height\":0"));
        check(!rejected &&
                  has(rejected.diagnostics, "out_of_range", "/steps/0/styles/0/background_gradient/radius/height"),
              "Invalid radial radii must retain their replay location");
    }
    std::get<kumihimo::RadialGradient>(*source.styles[0].background_gradient).stops.clear();
    source.steps[0] = kumihimo::ReplayReload{source.document, source.styles};
    check(load(save(source)) == source, "Radial two-color shorthand must round-trip");
    source.styles[0].background_gradient = kumihimo::ConicGradient{
        .center = {.25f, .75f}, .start_angle = -112.5f, .stops = {{.1f, {1, 0, 0, 0}}, {.9f, {0, 0, 1, .75f}}}};
    source.steps[0] = kumihimo::ReplayReload{source.document, source.styles};
    for (const auto version : {kumihimo::replay_version, kumihimo::replay_host_version}) {
        source.version = version;
        const auto conic = save(source);
        check(conic.find("\"kind\":\"conic\"") != std::string::npos && load(conic) == source &&
                  save(load(conic)) == conic && kumihimo::compare_replay(play(source), play(load(conic))).empty(),
              "Conic geometry, stops and rendered observations must round-trip in v1/v2");
        auto rejected = kumihimo::load_replay(changed(conic, "\"start_angle\":", "\"radius\":"));
        check(!rejected && has(rejected.diagnostics, "unknown_field", "/steps/0/styles/0/background_gradient/radius"),
              "Conic encoding must reject radial geometry rather than ignore it");
        rejected = kumihimo::load_replay(changed(conic, "\"center\":{\"x\":0.25", "\"center\":{\"x\":2"));
        check(!rejected && has(rejected.diagnostics, "out_of_range", "/steps/0/styles/0/background_gradient/center/x"),
              "Invalid conic centers must retain their replay location");
    }
    std::get<kumihimo::ConicGradient>(*source.styles[0].background_gradient).stops.clear();
    source.steps[0] = kumihimo::ReplayReload{source.document, source.styles};
    check(load(save(source)) == source, "Conic two-color shorthand must round-trip");
}

void border_gradients_round_trip() {
    auto source = recording();
    source.styles[0].border = {1, 1, 1, 1};
    source.styles[0].border_gradient = kumihimo::ConicGradient{
        .center = {.25f, .75f}, .start_angle = 45, .stops = {{.1f, {1, 0, 0, 0}}, {.9f, {0, 0, 1, .75f}}}};
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    const auto json = save(source);
    check(json.find("\"border_gradient\"") != std::string::npos && load(json) == source && save(load(json)) == json &&
              kumihimo::compare_replay(play(source), play(load(json))).empty(),
          "A border's gradient must round-trip and present the same");
    const auto rejected = kumihimo::load_replay(changed(json, "\"center\":{\"x\":0.25", "\"center\":{\"x\":2"));
    check(!rejected && has(rejected.diagnostics, "out_of_range", "/steps/0/styles/0/border_gradient/center/x"),
          "An invalid border gradient must report its own field");
    check(save(recording()).find("border_gradient") == std::string::npos,
          "A recording without one must keep its encoding");
}

void masks_round_trip() {
    auto source = recording();
    source.styles[0].mask = kumihimo::LinearGradient{{0, 0}, {0, 1}, {0, 0, 0, 1}, {0, 0, 0, 0}};
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    const auto json = save(source);
    check(json.find("\"mask\"") != std::string::npos && load(json) == source && save(load(json)) == json &&
              kumihimo::compare_replay(play(source), play(load(json))).empty(),
          "A mask must round-trip and present the same");
    source.styles[0].mask = kumihimo::ConicGradient{.center = {.25f, .75f}};
    const auto rejected = kumihimo::load_replay(changed(save(source), "\"center\":{\"x\":0.25", "\"center\":{\"x\":2"));
    check(!rejected && has(rejected.diagnostics, "out_of_range", "/styles/0/mask/center/x"),
          "An invalid mask must report its own field");
    check(save(recording()).find("\"mask\"") == std::string::npos, "A recording without one must keep its encoding");
}

void color_matrices_round_trip() {
    auto source = recording();
    source.styles[0].color_matrix = kumihimo::ColorMatrix::saturation(.25f);
    source.styles[0].transition = kumihimo::Transition{{.color_matrix = true}, .25f};
    source.styles[0].transition->timings.color_matrix = kumihimo::TransitionTiming{.5f};
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    const auto json = save(source);
    check(json.find("\"color_matrix\":[") != std::string::npos && load(json) == source && save(load(json)) == json &&
              kumihimo::compare_replay(play(source), play(load(json))).empty(),
          "A color matrix and its transition must round-trip and present the same");
    source.styles[0].color_matrix = kumihimo::ColorMatrix{};
    const std::string identity = "\"color_matrix\":[1,0,0,0,0,1,0,0,0,0,1,0]";
    const auto rejects = [&](const std::string& with, std::string_view code, std::string_view path) {
        const auto rejected = kumihimo::load_replay(changed(save(source), identity, with));
        return !rejected && has(rejected.diagnostics, code, path);
    };
    check(rejects("\"color_matrix\":[1,0,0]", "schema_type", "/styles/0/color_matrix") &&
              rejects("\"color_matrix\":[1,0,0,0,0,1,0,0,0,0,1,17]", "out_of_range", "/styles/0/color_matrix/11"),
          "An invalid color matrix must report its own field");
    check(save(recording()).find("\"color_matrix\"") == std::string::npos,
          "A recording without one must keep its encoding");
}

void blurs_round_trip() {
    auto source = recording();
    source.styles[0].blur = 2.5f;
    source.styles[0].transition = kumihimo::Transition{{.blur = true}, .25f};
    source.styles[0].transition->timings.blur = kumihimo::TransitionTiming{.5f};
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    const auto json = save(source);
    check(json.find("\"blur\":2.5") != std::string::npos && load(json) == source && save(load(json)) == json &&
              kumihimo::compare_replay(play(source), play(load(json))).empty(),
          "A blur and its transition must round-trip and present the same");
    source.steps.clear();
    const auto rejected = kumihimo::load_replay(changed(save(source), "\"blur\":2.5", "\"blur\":65"));
    check(!rejected && has(rejected.diagnostics, "out_of_range", "/styles/0/blur"),
          "An invalid blur must report its own field");
    check(save(recording()).find("\"blur\"") == std::string::npos, "A recording without one must keep its encoding");
}

void effects_round_trip() {
    using namespace kumihimo;
    auto source = recording();
    source.styles[0].effect =
        LayerEffect{"example.ripple", {.25f, Point{1, -2}, Color{.1f, .2f, .3f, .4f}}, 1.5f, -.5f, 12};
    auto named = source;
    named.styles[0].effect->parameters.clear();
    named.styles[0].effect->named_parameters = NamedShaderParameters{{"depth", 2.f}};
    named.styles[0].effect->parameter_animation["depth"].keyframes = {{0, 2.f}, {1, 4.f}};
    source.steps.push_back(ReplayReload{named.document, named.styles});
    for (auto version : {replay_version, replay_host_version}) {
        source.version = version;
        const auto json = save(source);
        check(load(json) == source && save(load(json)) == json &&
                  compare_replay(play(source), play(load(json))).empty(),
              "Layer effects must round-trip and present the same");
        const auto rejected = load_replay(changed(json, "\"reach\":12", "\"reach\":257"));
        check(!rejected && has(rejected.diagnostics, "out_of_range", "/steps/0/styles/0/effect/reach"),
              "An invalid effect must report its own field");
        const auto unknown = load_replay(changed(json, "\"reach\":12", "\"bounds\":12"));
        check(!unknown && has(unknown.diagnostics, "unknown_field", "/steps/0/styles/0/effect/bounds"),
              "An effect takes its own fields only");
    }
    source.steps.clear();
    source.styles[0].effect = LayerEffect{"example.ripple"};
    const auto plain = save(source);
    check(plain.find("\"reach\"") == std::string::npos && plain.find("\"time_rate\"") == std::string::npos &&
              save(recording()).find("\"effect\"") == std::string::npos,
          "What an effect leaves out must stay out of the encoding");
}

void outline_styles_round_trip() {
    auto source = recording();
    source.styles[0].outline = kumihimo::Outline{1.5f, 2, {.2f, .4f, .8f, .75f}, 4, 2, -3};
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    for (auto version : {kumihimo::replay_version, kumihimo::replay_host_version}) {
        source.version = version;
        const auto json = save(source);
        check(load(json) == source && save(load(json)) == json &&
                  kumihimo::compare_replay(play(source), play(load(json))).empty(),
              "Outline styles must reproduce initial/reloaded paint and canonical encoding in Replay v1/v2");
        auto rejected = kumihimo::load_replay(changed(json, "\"dash_length\":4", "\"dash_length\":0"));
        check(!rejected && has(rejected.diagnostics, "invalid_dash", "/steps/0/styles/0/outline/dash_length"),
              "Invalid replay dash patterns must reject before playback");
        rejected = kumihimo::load_replay(changed(json, "\"dash_offset\":-3", "\"phase\":-3"));
        check(!rejected && has(rejected.diagnostics, "unknown_field", "/steps/0/styles/0/outline/phase"),
              "Replay must reject unknown outline fields instead of ignoring them");
    }
    check(save(source).find("gradient") == std::string::npos, "An outline without a gradient must keep its encoding");
    source.steps.pop_back();
    source.styles[0].outline->gradient = kumihimo::ConicGradient{
        .center = {.25f, .75f}, .start_angle = 45, .stops = {{.1f, {1, 0, 0, 0}}, {.9f, {0, 0, 1, .75f}}}};
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    const auto painted = save(source);
    check(load(painted) == source && save(load(painted)) == painted &&
              kumihimo::compare_replay(play(source), play(load(painted))).empty(),
          "An outline's gradient must round-trip and present the same");
    const auto invalid = kumihimo::load_replay(changed(painted, "\"center\":{\"x\":0.25", "\"center\":{\"x\":2"));
    check(!invalid && has(invalid.diagnostics, "out_of_range", "/steps/0/styles/0/outline/gradient/center/x"),
          "An invalid outline gradient must report its own field");
    check(save(recording()).find("\"outline\"") == std::string::npos,
          "Absent outlines must preserve legacy replay encoding");
}

void transition_styles_round_trip() {
    auto source = recording();
    source.styles[0].transition = kumihimo::Transition{
        {.background = true, .box_shadow = true, .outline = true}, .12f, kumihimo::Easing::ease_out};
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    for (auto version : {kumihimo::replay_version, kumihimo::replay_host_version}) {
        source.version = version;
        const auto json = save(source);
        check(json.find("\"transition\":{\"duration\":0.12") != std::string::npos &&
                  json.find("\"properties\":[\"background\",\"box_shadow\",\"outline\"]") != std::string::npos,
              "Transitions encode their duration, easing and properties in declaration order");
        check(load(json) == source && save(load(json)) == json &&
                  kumihimo::compare_replay(play(source), play(load(json))).empty(),
              "Transition declarations must round-trip in initial/reloaded views in Replay v1/v2");
        auto rejected = kumihimo::load_replay(changed(json, "\"ease_out\"", "\"bounce\""));
        check(!rejected && has(rejected.diagnostics, "unknown_value", "/steps/0/styles/0/transition/easing"),
              "Unknown easings must reject");
        rejected =
            kumihimo::load_replay(changed(json, "\"box_shadow\",\"outline\"]", "\"box_shadow\",\"background\"]"));
        check(!rejected && has(rejected.diagnostics, "duplicate_value", "/steps/0/styles/0/transition/properties/2"),
              "Repeated transition properties must reject");
        rejected = kumihimo::load_replay(changed(json, "\"outline\"]", "\"display\"]"));
        check(!rejected && has(rejected.diagnostics, "unknown_value", "/steps/0/styles/0/transition/properties/2"),
              "Discrete display changes cannot be declared as transitions");
        rejected = kumihimo::load_replay(changed(json, "\"duration\":0.12", "\"duration\":-1"));
        check(!rejected && has(rejected.diagnostics, "out_of_range", "/steps/0/styles/0/transition/duration"),
              "Negative durations must reject before playback");
    }
    check(save(recording()).find("\"transition\"") == std::string::npos,
          "Absent transitions must preserve legacy replay encoding");
    source.styles[0].transition->properties.layout = true;
    const auto moving = save(source);
    check(moving.find("\"properties\":[\"background\",\"box_shadow\",\"outline\",\"layout\"]") != std::string::npos &&
              load(moving) == source,
          "A layout transition encodes and loads as the last property");
    source.styles[0].transition->properties.scroll = true;
    const auto scrolling = save(source);
    check(scrolling.find("\"layout\",\"scroll\"]") != std::string::npos && load(scrolling) == source,
          "A scroll transition must encode after the layout and load");
    source.styles[0].transition->timings.outline = kumihimo::TransitionTiming{.25f, kumihimo::Easing::linear};
    const auto timed = save(source);
    check(timed.find("\"timings\":{\"outline\":{\"duration\":0.25,\"easing\":\"linear\"}}") != std::string::npos &&
              load(timed) == source && save(load(timed)) == timed,
          "A field's own timing must encode under `timings` and round-trip");
    auto rejected = kumihimo::load_replay(changed(timed, "\"timings\":{\"outline\"", "\"timings\":{\"opacity\""));
    check(!rejected && has(rejected.diagnostics, "transition_timing", "/styles/0/transition/timings/opacity"),
          "A timing for a field the transition does not name must reject");
    rejected = kumihimo::load_replay(changed(timed, "\"timings\":{\"outline\"", "\"timings\":{\"display\""));
    check(!rejected && has(rejected.diagnostics, "unknown_value", "/styles/0/transition/timings/display"),
          "A timing for an unknown field must reject");
    check(timed.find("\"delay\"") == std::string::npos && timed.find("\"curve\"") == std::string::npos,
          "Transitions without a delay or a curve must keep their encoding");
    source.styles[0].transition->delay = .5f;
    source.styles[0].transition->timings.outline->curve = kumihimo::CubicBezier{.25f, -1, .75f, 2};
    source.styles[0].child_presence = kumihimo::ChildPresence{{.25f, kumihimo::Easing::linear, .125f}, {}};
    const auto late = save(source);
    check(late.find("\"curve\":{\"x1\":0.25,\"x2\":0.75,\"y1\":-1,\"y2\":2}") != std::string::npos &&
              late.find("\"delay\":0.125") != std::string::npos && load(late) == source && save(load(late)) == late,
          "Delays and curves of transitions, fields and fades must round-trip");
    rejected = kumihimo::load_replay(changed(late, "\"x1\":0.25", "\"x1\":2"));
    check(!rejected && has(rejected.diagnostics, "out_of_range", "/styles/0/transition/timings/outline/curve/x1"),
          "A curve out of range must reject");
}

void geometry_styles_round_trip() {
    using namespace kumihimo;
    auto source = recording();
    source.environment.animation = ReplayAnimation::clock;
    auto& style = source.styles.front();
    style.transform = {{8, -4}, {2, .5f}};
    style.transition = Transition{{.width = true, .height = true, .left = true, .transform = true}, 1, Easing::linear};
    auto replacement = source.styles;
    replacement.front().transform = {};
    source.steps.push_back(ReplayReload{source.document, replacement});
    source.steps.push_back(ReplayTick{std::chrono::milliseconds(500)});
    for (auto version : {replay_version, replay_host_version}) {
        source.version = version;
        const auto json = save(source);
        check(load(json) == source && save(load(json)) == json && play(load(json)) == play(source),
              "Geometry transition and transform declarations round-trip in Replay v1 and v2");
        const auto invalid = load_replay(changed(json, "\"scale\":{\"x\":2", "\"scale\":{\"x\":0"));
        check(!invalid && has(invalid.diagnostics, "invalid_transform_scale", "/styles/0/transform/scale"),
              "Replay rejects zero transform scale at its style path");
    }
    const auto upright = save(source);
    check(upright.find("\"rotation\"") == std::string::npos && upright.find("\"skew\"") == std::string::npos &&
              upright.find("\"origin\"") == std::string::npos,
          "Transforms without rotation, skew or an origin must keep their encoding");
    source.styles.front().transform = {{8, -4}, {2, .5f}, 30, -12.5f, {.5f, 1}};
    const auto turned = save(source);
    check(turned.find("\"rotation\":30") != std::string::npos && load(turned) == source &&
              save(load(turned)) == turned && play(load(turned)) == play(source),
          "Rotation, skew and origin must round-trip");
    const auto leaning = load_replay(changed(turned, "\"skew\":-12.5", "\"skew\":-90"));
    check(!leaning && has(leaning.diagnostics, "out_of_range", "/styles/0/transform/skew"),
          "Replay must reject a skew that folds the box at its style path");
    check(save(recording()).find("\"transform\"") == std::string::npos, "Identity transforms keep legacy encoding");
}

void child_presence_round_trip() {
    using namespace kumihimo;
    auto source = recording();
    source.environment.animation = ReplayAnimation::clock;
    source.styles.front().child_presence = ChildPresence{{1, Easing::linear}, {2, Easing::linear}};
    const auto quit = play(source).generations.front().boxes[3].border_box;
    const Point where{quit.origin.x + 10, quit.origin.y + 10};
    auto replacement = source.document;
    replacement.root.children.pop_back();
    auto styles = source.styles;
    styles.resize(3);
    source.steps = {ReplayFocus{AuthorIdTarget{"quit"}},      ReplayReload{replacement, styles},      ReplayTick{1s},
                    InputEvent{1us, PointerDown{{1}, where}}, InputEvent{2us, PointerUp{{1}, where}}, ReplayTick{2s}};
    for (auto version : {replay_version, replay_host_version}) {
        source.version = version;
        const auto json = save(source);
        const auto actual = play(source);
        check(load(json) == source && save(load(json)) == json && play(load(json)) == actual,
              "Presence timings round trip across initial and replacement views in Replay v1/v2");
        const auto& fading = actual.generations[2];
        const auto& settled = actual.generations[3];
        check(fading.boxes.size() == 3 && fading.boxes == settled.boxes, "Exiting children leave layout immediately");
        check(actual.actions.empty() && actual.semantics.back().focused == 1,
              "The exit stops receiving clicks and focus recovers to the surviving button");
        check(std::find(fading.paint.commands.begin(), fading.paint.commands.end(), DrawCommand{PushLayer{.5f}}) !=
                  fading.paint.commands.end(),
              "Clocked playback samples the exiting group at half opacity");
        check(std::none_of(settled.paint.commands.begin(), settled.paint.commands.end(),
                           [](const auto& command) { return std::holds_alternative<PushLayer>(command); }),
              "The exit layer retires at its endpoint");
        const auto invalid = load_replay(changed(json, "\"duration\":2", "\"duration\":-2"));
        check(!invalid && has(invalid.diagnostics, "out_of_range", "/steps/1/styles/0/child_presence/exit/duration"),
              "Negative exit duration rejects at its style path");
    }
    source.environment.animation = ReplayAnimation::fixed;
    const auto fixed = play(source);
    check(fixed.generations[1].paint == fixed.generations.back().paint, "Fixed replay paints the removal immediately");
    check(save(recording()).find("\"child_presence\"") == std::string::npos,
          "An absent declaration keeps legacy replay encoding");
}

void fill_shapes_round_trip() {
    auto source = recording();
    source.styles[0].background_shape = kumihimo::FillShape::ellipse;
    source.styles[0].background_antialias = false;
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    for (auto version : {kumihimo::replay_version, kumihimo::replay_host_version}) {
        source.version = version;
        const auto json = save(source);
        check(load(json) == source && save(load(json)) == json &&
                  kumihimo::compare_replay(play(source), play(load(json))).empty(),
              "Analytic fill must round-trip initial/reloaded style and pixels in Replay v1/v2");
        auto rejected =
            kumihimo::load_replay(changed(json, "\"background_shape\":\"ellipse\"", "\"background_shape\":\"blob\""));
        check(!rejected && has(rejected.diagnostics, "unknown_value", "/steps/0/styles/0/background_shape"),
              "Unknown replay shapes must reject before playback");
        rejected = kumihimo::load_replay(changed(json, "\"background_antialias\":false", "\"background_antialias\":1"));
        check(!rejected && has(rejected.diagnostics, "schema_type", "/steps/0/styles/0/background_antialias"),
              "Replay coverage must require a boolean");
    }
    const auto legacy = save(recording());
    check(legacy.find("\"background_shape\"") == std::string::npos &&
              legacy.find("\"background_antialias\"") == std::string::npos,
          "Default fill settings must preserve legacy Replay bytes");
}

void procedural_styles_round_trip() {
    auto source = recording();
    source.styles[0].background_procedural = kumihimo::ProceduralFill{
        "example.wave", {.25f, kumihimo::Point{1, -2}, kumihimo::Color{.1f, .2f, .3f, .4f}}, 1.5f, .75f};
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    for (auto version : {kumihimo::replay_version, kumihimo::replay_host_version}) {
        source.version = version;
        const auto json = save(source);
        check(load(json) == source && save(load(json)) == json &&
                  kumihimo::compare_replay(play(source), play(load(json))).empty(),
              "Procedural fills must round-trip identity, typed parameters, time and opacity in Replay v1/v2");
        check(json.find("\"time_rate\"") == std::string::npos, "Static fills must keep their fill-v1 encoding");
        auto moving = source;
        for (auto* styles : {&moving.styles, &std::get<kumihimo::ReplayReload>(moving.steps.back()).styles})
            (*styles)[0].background_procedural->time_rate = -.5f;
        const auto moving_json = save(moving);
        check(moving_json.find("\"time_rate\":-0.5") != std::string::npos && load(moving_json) == moving &&
                  save(load(moving_json)) == moving_json,
              "Moving fills must round-trip their time rate");
        auto invalid_rate = kumihimo::load_replay(changed(moving_json, "\"time_rate\":-0.5", "\"time_rate\":true"));
        check(!invalid_rate &&
                  has(invalid_rate.diagnostics, "schema_type", "/steps/0/styles/0/background_procedural/time_rate"),
              "Encoded time rates must be numbers");
        auto rejected = kumihimo::load_replay(changed(json, "{\"number\":0.25}", "{\"angle\":0.25}"));
        check(!rejected && has(rejected.diagnostics, "unknown_field",
                               "/steps/0/styles/0/background_procedural/parameters/0/angle"),
              "Unknown parameter kinds must reject before playback");
        rejected = kumihimo::load_replay(changed(json, "\"shader\":\"example.wave\"", "\"shader\":\"\""));
        check(!rejected &&
                  has(rejected.diagnostics, "invalid_identifier", "/steps/0/styles/0/background_procedural/shader"),
              "Replay must validate procedural identities");
    }
    check(save(recording()).find("\"background_procedural\"") == std::string::npos,
          "Absent procedural fills must preserve legacy Replay bytes");

    auto textured = recording();
    textured.styles[0].background_procedural =
        kumihimo::ProceduralFill{"example.texture", {kumihimo::ImageHandle{7ull}, .5f}, 0, 1};
    const auto textured_json = save(textured);
    check(textured_json.find("{\"texture\":7}") != std::string::npos && load(textured_json) == textured &&
              save(load(textured_json)) == textured_json,
          "Texture parameters must round-trip their image handles in Replay");
    for (const auto* handle : {"0", "1.5", "9007199254740992", "\"7\""}) {
        const auto invalid = kumihimo::load_replay(
            changed(textured_json, "{\"texture\":7}", std::string("{\"texture\":") + handle + "}"));
        check(!invalid &&
                  has(invalid.diagnostics, "schema_type", "/styles/0/background_procedural/parameters/0/texture"),
              "Encoded texture handles must be positive exact integers");
    }
    auto& handle = std::get<kumihimo::ImageHandle>(textured.styles[0].background_procedural->parameters[0]).value;
    handle = 9007199254740991ull;
    check(load(save(textured)) == textured, "The largest exact JSON integer is a valid texture handle");
    handle = 9007199254740992ull;
    const auto unencodable = kumihimo::save_replay(textured);
    check(!unencodable && has(unencodable.diagnostics, "out_of_range", "/styles/0/background_procedural/parameters/0"),
          "Texture handles beyond exact JSON integers must not be saved");
}

void custom_shape_styles_round_trip() {
    auto source = recording();
    source.styles[0].background_custom_shape = kumihimo::CustomShape{
        "example.blob", {.25f, kumihimo::Point{1, -2}, kumihimo::Color{.1f, .2f, .3f, .4f}}, 1.5f};
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    for (auto version : {kumihimo::replay_version, kumihimo::replay_host_version}) {
        source.version = version;
        const auto json = save(source);
        check(load(json) == source && save(load(json)) == json &&
                  kumihimo::compare_replay(play(source), play(load(json))).empty(),
              "Custom shapes must round-trip identity, typed parameters and time in Replay v1/v2");
        check(json.find("\"time_rate\"") == std::string::npos, "Static shapes must omit their time rate");
        check(json.find("\"stroke\"") == std::string::npos && json.find("\"glow\"") == std::string::npos,
              "Absent effects must preserve the encoding of an existing shape");
        auto moving = source;
        for (auto* styles : {&moving.styles, &std::get<kumihimo::ReplayReload>(moving.steps.back()).styles})
            (*styles)[0].background_custom_shape->time_rate = 2;
        const auto moving_json = save(moving);
        check(moving_json.find("\"time_rate\":2") != std::string::npos && load(moving_json) == moving &&
                  save(load(moving_json)) == moving_json,
              "Moving shapes must round-trip their time rate");
        auto rejected = kumihimo::load_replay(changed(json, "{\"number\":0.25}", "{\"angle\":0.25}"));
        check(!rejected && has(rejected.diagnostics, "unknown_field",
                               "/steps/0/styles/0/background_custom_shape/parameters/0/angle"),
              "Unknown shape parameter kinds must reject before playback");
        rejected = kumihimo::load_replay(changed(json, "\"shader\":\"example.blob\"", "\"shader\":\"\""));
        check(!rejected &&
                  has(rejected.diagnostics, "invalid_identifier", "/steps/0/styles/0/background_custom_shape/shader"),
              "Replay must validate custom shape identities");
        auto shaped = source;
        for (auto* styles : {&shaped.styles, &std::get<kumihimo::ReplayReload>(shaped.steps.back()).styles}) {
            (*styles)[0].background_procedural = kumihimo::ProceduralFill{"example.wave", {kumihimo::Point{3, 4}}, 2};
            (*styles)[0].background_custom_shape->stroke = kumihimo::SdfStroke{2, {1, 0, 0, .75f}};
            (*styles)[0].background_custom_shape->glow = kumihimo::SdfGlow{4, {0, 0, 1, .5f}};
        }
        const auto shaped_json = save(shaped);
        check(load(shaped_json) == shaped && save(load(shaped_json)) == shaped_json &&
                  kumihimo::compare_replay(play(shaped), play(load(shaped_json))).empty(),
              "A procedural fill inside a custom shape must round-trip both requests and the effects");
        rejected = kumihimo::load_replay(changed(shaped_json, "\"radius\":4", "\"radius\":-4"));
        check(!rejected &&
                  has(rejected.diagnostics, "out_of_range", "/steps/0/styles/0/background_custom_shape/glow/radius"),
              "A negative glow radius must reject at the Replay field");
    }
    check(save(recording()).find("\"background_custom_shape\"") == std::string::npos,
          "Absent custom shapes must preserve legacy Replay bytes");
}

void named_shader_parameters_round_trip() {
    using namespace kumihimo;
    auto source = recording();
    source.styles[0].background_procedural =
        ProceduralFill{.shader = "example.texture",
                       .time_rate = 1,
                       .named_parameters = NamedShaderParameters{{"tiles", ImageHandle{9007199254740991ull}},
                                                                 {"phase", .25f},
                                                                 {"center", Point{1, -2}},
                                                                 {"tint", Color{.1f, .2f, .3f, .4f}}}};
    source.styles[0].background_custom_shape =
        CustomShape{.shader = "example.blob", .named_parameters = NamedShaderParameters{}};
    auto reload_styles = source.styles;
    reload_styles[0].background_custom_shape->named_parameters->emplace("radius", 2.f);
    source.steps.push_back(ReplayReload{source.document, reload_styles});
    for (auto version : {replay_version, replay_host_version}) {
        source.version = version;
        const auto json = save(source);
        check(json.find("\"parameters\":{\"center\":") != std::string::npos &&
                  json.find("\"parameters\":{}") != std::string::npos && load(json) == source &&
                  save(load(json)) == json && compare_replay(play(source), play(load(json))).empty(),
              "Named parameters must round-trip canonically in initial and reloaded Replay v1/v2 styles");
        auto rejected = load_replay(
            changed(json, "\"radius\":{\"number\":2}", "\"radius\":{\"number\":2},\"radius\":{\"number\":3}"));
        check(!rejected && has(rejected.diagnostics, "duplicate_member",
                               "/steps/0/styles/0/background_custom_shape/parameters/radius"),
              "Duplicate named parameters must reject at their JSON key");
        rejected = load_replay(changed(json, "\"radius\":", "\"bad/radius\":"));
        check(!rejected && has(rejected.diagnostics, "invalid_identifier",
                               "/steps/0/styles/0/background_custom_shape/parameters/bad~1radius"),
              "Invalid named parameters must use an escaped diagnostic key");
    }
    source.styles[0].background_procedural->named_parameters->at("tiles") = ImageHandle{9007199254740992ull};
    const auto rejected = save_replay(source);
    check(!rejected && has(rejected.diagnostics, "out_of_range", "/styles/0/background_procedural/parameters/tiles"),
          "Named texture handles obey Replay's exact JSON integer limit");
}

void shader_parameter_animation_round_trip() {
    using namespace kumihimo;
    auto source = recording();
    source.styles[0].background_procedural = ProceduralFill{
        .shader = "example.wave",
        .named_parameters = NamedShaderParameters{{"center", Point{1, 2}}},
        .parameter_animation = {
            {"center",
             {.keyframes = {{0, Point{1, 2}}, {1, Point{3, 4}}}, .easing = Easing::ease_in_out, .repeat = true}}}};
    auto reload = source.styles;
    reload[0].background_custom_shape =
        CustomShape{.shader = "example.blob",
                    .named_parameters = NamedShaderParameters{{"radius", 2.f}},
                    .parameter_animation = {{"radius", {.keyframes = {{0, 2.f}, {1, 4.f}}}}}};
    source.environment.animation = ReplayAnimation::clock;
    source.steps.push_back(ReplayReload{source.document, reload});
    source.steps.push_back(ReplayTick{std::chrono::milliseconds(250)});
    for (auto version : {replay_version, replay_host_version}) {
        source.version = version;
        const auto json = save(source);
        check(json.find("\"parameter_animation\":{\"center\":") != std::string::npos &&
                  json.find("\"parameter_animation\":{\"radius\":") != std::string::npos && load(json) == source &&
                  save(load(json)) == json && compare_replay(play(source), play(load(json))).empty(),
              "Shader parameter tracks must round-trip in initial and reloaded Replay v1/v2 styles");
        auto rejected = load_replay(
            changed(json, "\"parameter_animation\":{\"radius\":", "\"parameter_animation\":{\"bad/radius\":"));
        check(!rejected && has(rejected.diagnostics, "invalid_identifier",
                               "/steps/0/styles/0/background_custom_shape/parameter_animation/bad~1radius"),
              "A malformed track name must reject at its escaped JSON key");
        rejected =
            load_replay(changed(json, "\"time\":1,\"value\":{\"number\":4}", "\"time\":0,\"value\":{\"number\":4}"));
        check(!rejected && has(rejected.diagnostics, "keyframe_time",
                               "/steps/0/styles/0/background_custom_shape/parameter_animation/radius/keyframes/1/time"),
              "Replay must reject duplicate key times at the authored keyframe");
    }
    check(save(recording()).find("\"parameter_animation\"") == std::string::npos,
          "Static Replay recordings keep their canonical encoding");
}

void shadow_styles_round_trip() {
    auto source = recording();
    source.styles[0].box_shadow = kumihimo::BoxShadow{{-2, 4}, 7, {.2f, .3f, .4f, .5f}};
    source.steps.push_back(kumihimo::ReplayReload{source.document, source.styles});
    source.steps.push_back(kumihimo::ReplayResize{{160, 100}});
    for (auto version : {kumihimo::replay_version, kumihimo::replay_host_version}) {
        source.version = version;
        const auto json = save(source);
        check(json.find("\"inset\"") == std::string::npos,
              "Outer shadows must retain their pre-inset canonical encoding");
        check(load(json) == source && save(load(json)) == json &&
                  kumihimo::compare_replay(play(source), play(load(json))).empty(),
              "Shadow styles must round-trip initial/reloaded views and reproduce paint in Replay v1/v2");
        auto rejected = kumihimo::load_replay(changed(json, "\"softness\":7", "\"softness\":-1"));
        check(!rejected && has(rejected.diagnostics, "out_of_range", "/steps/0/styles/0/box_shadow/softness"),
              "Invalid encoded shadows must reject before playback with located diagnostics");
        check(json.find("\"blur\"") == std::string::npos && json.find("\"spread\"") == std::string::npos,
              "Distance shadows must retain their pre-blur canonical encoding");
        rejected = kumihimo::load_replay(changed(json, "\"softness\":7", "\"softness\":7,\"radius\":7"));
        check(!rejected && has(rejected.diagnostics, "unknown_field", "/steps/0/styles/0/box_shadow/radius"),
              "Shadow encoding must not silently accept unknown effect parameters");
        auto blurred = source;
        for (auto* styles : {&blurred.styles, &std::get<kumihimo::ReplayReload>(blurred.steps[0]).styles})
            (*styles)[0].box_shadow =
                kumihimo::BoxShadow{.offset = {-2, 4}, .color = {.2f, .3f, .4f, .5f}, .blur = 6, .spread = -1.5f};
        const auto blurred_json = save(blurred);
        check(load(blurred_json) == blurred && save(load(blurred_json)) == blurred_json &&
                  kumihimo::compare_replay(play(blurred), play(load(blurred_json))).empty(),
              "Gaussian shadows with spread must round-trip and reproduce paint in Replay v1/v2");
        rejected = kumihimo::load_replay(changed(blurred_json, "\"blur\":6", "\"blur\":-6"));
        check(!rejected && has(rejected.diagnostics, "out_of_range", "/steps/0/styles/0/box_shadow/blur"),
              "Encoded blur must reject negative deviations");
        rejected = kumihimo::load_replay(changed(blurred_json, "\"softness\":0", "\"softness\":2"));
        check(!rejected && has(rejected.diagnostics, "unsupported_combination", "/steps/0/styles/0/box_shadow/blur"),
              "Encoded shadows must reject softness combined with blur");
        check(json.find("extra_shadows") == std::string::npos, "An empty shadow list must stay omitted");
        auto listed = source;
        for (auto* styles : {&listed.styles, &std::get<kumihimo::ReplayReload>(listed.steps[0]).styles})
            (*styles)[0].extra_shadows = {kumihimo::BoxShadow{.offset = {0, 8}, .color = {0, 0, 0, .25f}, .blur = 12},
                                          kumihimo::BoxShadow{{1, 1}, 1.5f, {1, 1, 1, .5f}, true}};
        const auto listed_json = save(listed);
        check(listed_json.find("\"extra_shadows\":[") != std::string::npos && load(listed_json) == listed &&
                  save(load(listed_json)) == listed_json &&
                  kumihimo::compare_replay(play(listed), play(load(listed_json))).empty(),
              "Shadow lists must round-trip in order and reproduce paint in Replay v1/v2");
        rejected = kumihimo::load_replay(changed(listed_json, "\"softness\":1.5", "\"softness\":-1"));
        check(!rejected && has(rejected.diagnostics, "out_of_range", "/steps/0/styles/0/extra_shadows/1/softness"),
              "Invalid listed shadows must reject at their index");
        auto inset = source;
        inset.styles[0].box_shadow->inset = true;
        auto& reload = std::get<kumihimo::ReplayReload>(inset.steps[0]);
        reload.styles[0].box_shadow->inset = true;
        const auto inset_json = save(inset);
        check(load(inset_json) == inset && save(load(inset_json)) == inset_json &&
                  kumihimo::compare_replay(play(inset), play(load(inset_json))).empty(),
              "Inset styles and reloads must round-trip and reproduce drawing in Replay v1/v2");
        rejected = kumihimo::load_replay(changed(inset_json, "\"inset\":true", "\"inset\":1"));
        check(!rejected && has(rejected.diagnostics, "schema_type", "/steps/0/styles/0/box_shadow/inset"),
              "Encoded inset flags must reject nonboolean values");
        const auto explicit_outer = load(
            changed(changed(inset_json, "\"inset\":true", "\"inset\":false"), "\"inset\":true", "\"inset\":false"));
        check(explicit_outer == source && save(explicit_outer) == json,
              "Explicit false inset flags must normalize to legacy outer-shadow bytes");
        inset.styles[0].box_shadow->inset = false;
        check(load(save(inset)) == inset && kumihimo::compare_replay(play(inset), play(load(save(inset)))).empty(),
              "Replay must preserve replacement of an outer shadow by an inset shadow on reload");
    }
    const auto legacy = save(recording());
    check(legacy.find("box_shadow") == std::string::npos && load(legacy) == recording(),
          "Absent shadows must preserve legacy canonical Replay bytes");
}

void compatible_pointer_policy_round_trips() {
    for (const auto version : {kumihimo::replay_version, kumihimo::replay_host_version}) {
        auto source = recording();
        source.version = version;
        const auto legacy = save(source);
        check(legacy.find("compatible_pointer") == std::string::npos && load(legacy) == source,
              "Default pointer policy must not change legacy canonical JSON");
        source.policy.compatible_pointer = true;
        const auto point = play(source).generations[0].boxes[1].border_box.origin;
        source.steps = {kumihimo::InputEvent{1us, kumihimo::PointerDown{{1}, point}},
                        kumihimo::ReplayReload{source.document, source.styles},
                        kumihimo::InputEvent{2us, kumihimo::PointerUp{{1}, point}}};
        const auto json = save(source);
        check(json.find("\"compatible_pointer\":true") != std::string::npos && load(json) == source &&
                  save(load(json)) == json && play(load(json)) == play(source) && play(source).actions.size() == 1,
              "The opt-in must round-trip and reproduce replacement activation in replay v1 and v2");
        auto invalid = kumihimo::load_replay(changed(json, "\"compatible_pointer\":true", "\"compatible_pointer\":0"));
        check(!invalid && has(invalid.diagnostics, "schema_type", "/policy/compatible_pointer") &&
                  invalid.diagnostics[0].byte_offset.has_value(),
              "A malformed pointer policy needs a located diagnostic");
        const auto explicit_false = load(changed(json, "\"compatible_pointer\":true", "\"compatible_pointer\":false"));
        check(!explicit_false.policy.compatible_pointer && play(explicit_false).actions.empty() &&
                  save(explicit_false).find("compatible_pointer") == std::string::npos,
              "Explicit false must retain tree-identity behavior and canonical omission");
    }
}

void animation_clock_declaration_round_trips() {
    for (const auto version : {kumihimo::replay_version, kumihimo::replay_host_version}) {
        auto source = recording();
        source.version = version;
        source.styles[0].background_procedural = kumihimo::ProceduralFill{"kumihimo.test.wave", {}, .5f, 1, 2};
        source.steps = {kumihimo::ReplayTick{250ms}};
        const auto legacy = save(source);
        check(legacy.find("\"animation\"") == std::string::npos && load(legacy) == source,
              "The fixed default must not change legacy canonical JSON");
        source.environment.animation = kumihimo::ReplayAnimation::clock;
        const auto json = save(source);
        check(json.find("\"animation\":\"clock\"") != std::string::npos && load(json) == source &&
                  save(load(json)) == json && play(load(json)) == play(source),
              "The clock declaration must round-trip and reproduce playback in replay v1 and v2");
        check(play(load(legacy)) != play(source), "The clock declaration must change evaluated paint");
        const auto explicit_fixed = load(changed(json, "\"animation\":\"clock\"", "\"animation\":\"fixed\""));
        check(explicit_fixed.environment.animation == kumihimo::ReplayAnimation::fixed &&
                  save(explicit_fixed) == legacy,
              "Explicit fixed must load as the default and save with canonical omission");
        for (const auto& [encoded, code] :
             {std::pair{"\"animation\":\"wall\"", "unknown_value"}, std::pair{"\"animation\":1", "schema_type"}}) {
            auto invalid = kumihimo::load_replay(changed(json, "\"animation\":\"clock\"", encoded));
            check(!invalid && has(invalid.diagnostics, code, "/environment/animation") &&
                      invalid.diagnostics[0].byte_offset.has_value(),
                  "A malformed animation declaration needs a located diagnostic");
        }
    }
}

void loading_rejects_malformed_input() {
    auto base_recording = recording();
    base_recording.steps.push_back(kumihimo::InputEvent{1us, kumihimo::FocusNext{}});
    base_recording.steps.push_back(kumihimo::ReplayFocus{kumihimo::AuthorIdTarget{"start"}});
    const auto base = save(base_recording);
    const auto reject = [&](const std::string& json, std::string_view code, std::string_view path) {
        const auto loaded = kumihimo::load_replay(json);
        check(!loaded && has(loaded.diagnostics, code, path),
              "Expected " + std::string(code) + " at " + std::string(path));
        for (const auto& diagnostic : loaded.diagnostics)
            check(diagnostic.byte_offset.has_value(), "Load diagnostics must carry a byte offset");
    };
    reject(changed(base, "\"version\":1,\"viewport\"", "\"version\":3,\"viewport\""), "unsupported_version",
           "/version");
    reject(changed(base, "\"version\":1,\"viewport\"", "\"version\":1.5,\"viewport\""), "schema_type", "/version");
    reject(changed(base, "\"actions\":[", "\"x/~\":0,\"actions\":["), "unknown_field", "/x~1~0");
    reject(changed(base, "\"actions\":[", "\"actions\":[],\"actions\":["), "duplicate_member", "/actions");
    reject(changed(base, "\"actions\":[\"quit-game\"", "\"actions\":[\"quit-game\",\"quit-game\""), "duplicate_action",
           "/actions/1");
    reject(changed(base, "\"actions\":[\"quit-game\"", "\"actions\":[\"\""), "invalid_identifier", "/actions/0");
    reject(changed(base, "\"policy\":{\"press_focus\":false,", "\"policy\":{"), "missing_field", "/policy/press_focus");
    reject(changed(base, "\"press_focus\":false", "\"press_focus\":0"), "schema_type", "/policy/press_focus");
    reject(changed(base, "\"scale\":1", "\"scale\":0"), "out_of_range", "/environment/scale");
    reject(changed(base, "\"scale\":1", "\"scale\":1e39"), "out_of_range", "/environment/scale");
    reject(changed(base, "\"locale\":\"und\"", "\"locale\":\"ja_JP\""), "invalid_locale", "/environment/locale");
    reject(changed(base, "\"locale\":\"und\"", "\"locale\":\"x-private\""), "invalid_locale", "/environment/locale");
    reject(changed(base, "{\"kind\":\"placeholder\"}", "{\"kind\":\"system\"}"), "unknown_value",
           "/environment/text/kind");
    reject(changed(base, "{\"kind\":\"placeholder\"}", "{\"id\":\"fonts\",\"kind\":\"placeholder\"}"), "unknown_field",
           "/environment/text/id");
    reject(changed(base, "{\"kind\":\"placeholder\"}", "{\"id\":\"fonts\",\"kind\":\"font_profile\"}"), "missing_field",
           "/environment/text/sha256");
    reject(changed(base, "{\"kind\":\"placeholder\"}",
                   "{\"id\":\"fonts\",\"kind\":\"font_profile\",\"sha256\":\"" + std::string(64, 'A') + "\"}"),
           "invalid_digest", "/environment/text/sha256");
    reject(changed(base, "{\"kind\":\"placeholder\"}",
                   "{\"id\":\"\",\"kind\":\"font_profile\",\"sha256\":\"" + std::string(64, 'a') + "\"}"),
           "invalid_identifier", "/environment/text/id");
    reject(changed(base, "\"viewport\":{\"height\":120,", "\"viewport\":{\"height\":-1,"), "out_of_range",
           "/viewport/height");
    reject(changed(base, "\"opacity\":1", "\"opacity\":2"), "out_of_range", "/styles/0/opacity");
    reject(changed(base, "\"display\":\"flex\"", "\"display\":\"table\""), "unknown_value", "/styles/0/display");
    reject(changed(base, "\"max_width\":\"none\"", "\"max_width\":\"auto\""), "unknown_value", "/styles/0/max_width");
    reject(changed(base, "\"width\":\"auto\"", "\"width\":null"), "schema_type", "/styles/0/width");
    reject(changed(base, "\"weight\":400", "\"weight\":70000"), "schema_type", "/styles/0/text/weight");
    reject(changed(base, "\"weight\":400", "\"weight\":0"), "out_of_range", "/styles/0/text/weight");
    reject(changed(base, "\"styles\":[{", "\"styles\":[{\"extra\":0,"), "unknown_field", "/styles/0/extra");
    reject(changed(base, "\"document\":{", "\"document\":{\"x\":0,"), "unknown_field", "/document/x");
    reject(changed(base, "\"version\":1},\"environment\"", "\"version\":2},\"environment\""), "unsupported_version",
           "/document/version");
    reject(changed(base, "\"events\":{\"activate\":\"quit-game\"}", "\"events\":{\"activate\":\"exit\"}"),
           "unknown_action", "/document/root/children/1/events/activate");
    reject(changed(base, "{\"timestamp\":1,\"type\":\"focus_next\"}",
                   "{\"key\":\"tab\",\"timestamp\":1,\"type\":\"key_down\"}"),
           "unsupported_event", "/steps/0/type");
    reject(changed(base, "\"type\":\"focus_next\"", "\"type\":\"hover\""), "unknown_value", "/steps/0/type");
    reject(changed(base, "{\"timestamp\":1,\"type\":\"focus_next\"}", "{\"type\":\"focus_next\"}"), "missing_field",
           "/steps/0/timestamp");
    reject(changed(base, "\"timestamp\":1,", "\"timestamp\":1.5,"), "schema_type", "/steps/0/timestamp");
    reject(changed(base, "\"timestamp\":1,", "\"timestamp\":-1,"), "out_of_range", "/steps/0/timestamp");
    reject(changed(base, "\"timestamp\":1,", "\"timestamp\":9007199254740992,"), "schema_type", "/steps/0/timestamp");
    reject(changed(base, "{\"id\":\"start\",\"kind\":\"id\"}", "{\"id\":\"start\",\"kind\":\"name\"}"), "unknown_value",
           "/steps/1/target/kind");
    reject(changed(base, "{\"id\":\"start\",\"kind\":\"id\"}", "{\"children\":[-1],\"kind\":\"path\"}"), "schema_type",
           "/steps/1/target/children/0");
    reject(changed(base, "{\"id\":\"start\",\"kind\":\"id\"}",
                   "{\"kind\":\"semantic\",\"name\":\"Start\",\"role\":\"hyperlink\"}"),
           "unknown_value", "/steps/1/target/role");
    reject(changed(base, "\"type\":\"focus\"}", "\"type\":\"focus\",\"binding\":\"activate\"}"), "unknown_field",
           "/steps/1/binding");

    const auto parse = [](const std::string& json, std::string_view code) {
        const auto loaded = kumihimo::load_replay(json);
        check(!loaded && loaded.diagnostics.size() == 1 && loaded.diagnostics[0].code == code,
              "Expected parser diagnostic " + std::string(code));
    };
    parse(base.substr(0, base.size() - 2), "json_syntax");
    parse(std::string(kumihimo::max_serialized_replay_bytes + 1, ' '), "size_limit");
    std::string values = "[";
    for (std::size_t i = 0; i < kumihimo::max_replay_json_values; ++i) values += "0,";
    values += "0]";
    parse(values, "json_value_limit");

    std::string many =
        "{\"actions\":[],\"document\":{\"root\":{\"type\":\"Box\"},\"version\":1},\"environment\":"
        "{\"locale\":\"und\",\"scale\":1,\"text\":{\"kind\":\"placeholder\"}},\"policy\":{\"press_focus\":"
        "false,\"reveal_focus\":false},\"steps\":[";
    for (std::size_t i = 0; i <= kumihimo::max_replay_steps; ++i)
        many += (i ? ",{" : "{") + std::string("\"timestamp\":0,\"type\":\"activate\"}");
    many += "],\"styles\":[],\"version\":1,\"viewport\":{\"height\":1,\"width\":1}}";
    reject(many, "out_of_range", "/steps");
}

void saving_rejects_invalid_recordings() {
    const auto reject = [](auto mutate, std::string_view code, std::string_view path) {
        auto value = recording();
        mutate(value);
        const auto saved = kumihimo::save_replay(value);
        check(!saved && has(saved.diagnostics, code, path),
              "Expected " + std::string(code) + " at " + std::string(path));
    };
    using R = kumihimo::ReplayRecording;
    reject([](R& r) { r.version = 0; }, "unsupported_version", "/version");
    reject([](R& r) { r.environment.scale = std::numeric_limits<float>::quiet_NaN(); }, "invalid_number",
           "/environment/scale");
    reject([](R& r) { r.environment.scale = -1; }, "out_of_range", "/environment/scale");
    reject([](R& r) { r.environment.locale = ""; }, "invalid_locale", "/environment/locale");
    reject([](R& r) { r.environment.locale = "en--US"; }, "invalid_locale", "/environment/locale");
    reject([](R& r) { r.environment.locale = "en-abcdefghi"; }, "invalid_locale", "/environment/locale");
    reject([](R& r) { r.environment.text.id = "fonts"; }, "invalid_text_service", "/environment/text");
    reject([](R& r) { r.environment.text.kind = static_cast<kumihimo::ReplayText::Kind>(9); }, "unknown_value",
           "/environment/text/kind");
    reject(
        [](R& r) {
            r.environment.text = {kumihimo::ReplayText::Kind::font_profile, std::string(257, 'x'),
                                  std::string(64, '0')};
        },
        "invalid_identifier", "/environment/text/id");
    reject([](R& r) { r.environment.text = {kumihimo::ReplayText::Kind::font_profile, "\xff", std::string(64, '0')}; },
           "invalid_utf8", "/environment/text/id");
    reject([](R& r) { r.environment.text = {kumihimo::ReplayText::Kind::font_profile, "fonts", std::string(63, '0')}; },
           "invalid_digest", "/environment/text/sha256");
    reject([](R& r) { r.context.actions.insert(""); }, "invalid_identifier", "/actions/0");
    reject([](R& r) { r.context.actions.erase("quit-game"); }, "unknown_action",
           "/document/root/children/1/events/activate");
    reject([](R& r) { r.viewport.width = std::numeric_limits<float>::infinity(); }, "invalid_number",
           "/viewport/width");
    reject([](R& r) { r.styles[1].opacity = -1; }, "out_of_range", "/styles/1/opacity");
    reject([](R& r) { r.styles[0].text.size = std::numeric_limits<float>::infinity(); }, "invalid_number",
           "/styles/0/text/size");
    reject([](R& r) { r.steps.push_back(kumihimo::InputEvent{1us, kumihimo::KeyDown{kumihimo::Key::tab}}); },
           "unsupported_event", "/steps/0/event");
    reject([](R& r) { r.steps.push_back(kumihimo::InputEvent{1us, kumihimo::TextInput{"a"}}); }, "unsupported_event",
           "/steps/0/event");
    reject(
        [](R& r) {
            r.steps.push_back(kumihimo::InputEvent{std::chrono::microseconds{1LL << 60}, kumihimo::Activate{}});
        },
        "out_of_range", "/steps/0/timestamp");
    reject([](R& r) { r.steps.push_back(kumihimo::InputEvent{-1us, kumihimo::Activate{}}); }, "out_of_range",
           "/steps/0/timestamp");
    reject([](R& r) { r.steps.push_back(kumihimo::InputEvent{1us, kumihimo::PointerDown{{1}, {std::nanf(""), 0}}}); },
           "invalid_number", "/steps/0/position/x");
    reject([](R& r) { r.steps.push_back(kumihimo::ReplayResize{{-1, 1}}); }, "out_of_range", "/steps/0/viewport/width");
    reject(
        [](R& r) {
            auto styles = menu_styles(1);
            styles[1].gap = -1;
            r.steps.push_back(kumihimo::ReplayReload{menu({button("x", "X", "missing")}), styles});
        },
        "out_of_range", "/steps/0/styles/1/gap");
    reject([](R& r) { r.steps.push_back(kumihimo::ReplayReload{menu({button("x", "X", "missing")}), menu_styles(1)}); },
           "unknown_action", "/steps/0/document/root/children/0/events/activate");
    reject(
        [](R& r) {
            r.steps.push_back(
                kumihimo::ReplayFocus{kumihimo::PointTarget{{0, std::numeric_limits<float>::infinity()}}});
        },
        "invalid_number", "/steps/0/target/position/y");
    reject([](R& r) { r.steps.push_back(kumihimo::ReplayFocus{kumihimo::AuthorIdTarget{"\xc0"}}); }, "invalid_utf8",
           "/steps/0/target/id");
    reject([](R& r) { r.steps.push_back(kumihimo::ReplaySemanticAction{kumihimo::AuthorIdTarget{"start"}, "\xff"}); },
           "invalid_utf8", "/steps/0/binding");
    reject(
        [](R& r) { r.steps.resize(kumihimo::max_replay_steps + 1, kumihimo::InputEvent{0us, kumihimo::Activate{}}); },
        "out_of_range", "/steps");
}

void playback_checks_the_environment() {
    kumihimo::PlaceholderTextShaper text;
    auto value = recording();
    value.environment.scale = 0;
    value.environment.locale = "日本";
    const auto played = kumihimo::play_replay(value, text);
    check(!played && has(played.diagnostics, "out_of_range", "/environment/scale") &&
              has(played.diagnostics, "invalid_locale", "/environment/locale"),
          "Playback must reject an invalid environment");
    const auto opened = kumihimo::ReplaySession::open(value, text);
    check(!opened && has(opened.diagnostics, "out_of_range", "/environment/scale"),
          "Sessions must check the environment");
    value = recording();
    value.environment = {1.25f, "en-US", {kumihimo::ReplayText::Kind::font_profile, "fonts", std::string(64, 'f')}};
    auto declared = play(value);
    check(declared.generations[0].device_scale == 1.25f, "Initial scale was not observed");
    declared.generations[0].device_scale = 1;
    check(declared == play(recording()), "Environment changed logical geometry or interaction");
    value = recording();
    value.steps = {kumihimo::ReplayScale{0}, kumihimo::ReplayTick{-1us}};
    check(has(kumihimo::save_replay(value).diagnostics, "out_of_range", "/steps/0/scale") &&
              has(kumihimo::save_replay(value).diagnostics, "out_of_range", "/steps/1/time"),
          "Invalid scale/tick saved");
    value.steps = {kumihimo::ReplayTick{9007199254740992us}};
    check(has(kumihimo::save_replay(value).diagnostics, "out_of_range", "/steps/0/time"),
          "Inexact animation time saved");
}

void sha256_matches_fips_vectors() {
    check(kumihimo::detail::sha256_hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "empty");
    check(kumihimo::detail::sha256_hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "abc");
    check(kumihimo::detail::sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
          "two-block message");
    check(kumihimo::detail::sha256_hex(std::string(1000000, 'a')) ==
              "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
          "million a");
}

} // namespace

int main() {
    try {
        round_trip_preserves_every_field();
        loaded_recordings_replay_identically();
        stack_styles_round_trip();
        grid_styles_round_trip();
        width_layouts_round_trip();
        span_and_absolute_styles_round_trip();
        wrap_styles_round_trip();
        reload_offsets_round_trip();
        text_editing_round_trips();
        command_arguments_round_trip();
        z_index_styles_round_trip();
        composition_styles_round_trip();
        gradient_styles_round_trip();
        border_gradients_round_trip();
        masks_round_trip();
        color_matrices_round_trip();
        blurs_round_trip();
        effects_round_trip();
        shadow_styles_round_trip();
        outline_styles_round_trip();
        fill_shapes_round_trip();
        transition_styles_round_trip();
        child_presence_round_trip();
        procedural_styles_round_trip();
        custom_shape_styles_round_trip();
        named_shader_parameters_round_trip();
        shader_parameter_animation_round_trip();
        loading_rejects_malformed_input();
        compatible_pointer_policy_round_trips();
        animation_clock_declaration_round_trips();
        geometry_styles_round_trip();
        saving_rejects_invalid_recordings();
        playback_checks_the_environment();
        sha256_matches_fips_vectors();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "replay serialization tests passed\n";
    return 0;
}
