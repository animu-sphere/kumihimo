#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/commands/execution.hpp>
#include <kumihimo/input/scroll.hpp>
#include <kumihimo/inspection/offscreen_runner.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <iostream>
#include <algorithm>
#include <charconv>
#include <functional>
#include <tuple>
#include <limits>
#include <stdexcept>

using namespace kumihimo;
namespace ui = kumihimo::authoring;
using namespace std::chrono_literals;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
template<class T> T take(Result<T> result) {
    if (!result) {
        const auto& error = result.diagnostics.front();
        throw std::runtime_error(error.code + " at " + error.path + ": " + error.message);
    }
    return std::move(*result.value);
}
// Observed names, with a checkbox's checked state or a text input's value recorded beside its label.
template<class Node> std::string checked_name(const Node& node) {
    if (node.role == SemanticRole::text_input) return node.name + " " + node.value.value_or("");
    if (node.role != SemanticRole::checkbox) return node.name;
    return (node.selected == true ? "checked " : "unchecked ") + node.name;
}
const ValidationContext actions{{"settings.toggle", "settings.edit", "settings.apply", "settings.section.account",
                                 "settings.section.feature", "settings.section.about", "settings.appearance"}};
constexpr Size viewport{480, 240};
// Opaque fixture expression identity; the runtime opens no source file.
const SourceLocation form_source{"fixture://settings-form", {0, 20}};

// Application-owned styles use the ordinary cascade, not a widget style engine.
constexpr Color apply_ink{0.15f, 0.3f, 0.55f, 1};
constexpr Color hover_border{0.2f, 0.5f, 0.8f, 1};
constexpr Color focus_border{0.7f, 0.35f, 0.1f, 1};
constexpr Color active_border{0.15f, 0.25f, 0.45f, 1};
constexpr Color disabled_border{0.6f, 0.6f, 0.6f, 1};
constexpr Color disabled_ink{0.45f, 0.45f, 0.45f, 1};
struct SettingsAppearance {
    Theme theme;
    StyleSheet sheet;
    bool operator==(const SettingsAppearance&) const = default;
};
SettingsAppearance appearance(bool compact, bool feedback = false) {
    const auto token = [](std::string property, std::string name) -> ThemeBinding {
        return {std::move(property), {std::move(name), {}}};
    };
    SettingsAppearance result;
    result.theme.variables = {
        {"body-size", ThemeValue{compact ? 14.f : 16.f}},
        {"spacing", ThemeValue{compact ? 8.f : 12.f}},
        {"control-padding", ThemeValue{compact ? Edges{2, 2, 2, 2} : Edges{4, 4, 4, 4}}},
        {"ink", ThemeValue{compact ? Color{0.1f, 0.15f, 0.2f, 1} : Color{0.2f, 0.2f, 0.25f, 1}}},
        {"surface", ThemeValue{compact ? Color{0.85f, 0.9f, 0.95f, 1} : Color{0.95f, 0.95f, 0.98f, 1}}}};
    result.theme.defaults.rules = {{StyleSelector::of_id("settings"),
                                    {},
                                    {token("text/size", "body-size"), token("color", "ink"), token("gap", "spacing")}},
                                   {StyleSelector::of_class("control"),
                                    {.corner_radius = 1.f},
                                    {token("padding", "control-padding"), token("background", "surface")}}};
    result.sheet.rules = {
        {StyleSelector::of_class("control"),
         {.border = Edges{1, 1, 1, 1}, .border_color = Color{0.35f, 0.4f, 0.5f, 1}, .corner_radius = 4.f}},
        {StyleSelector::of_class("section"), {.text = {.weight = std::uint16_t{600}}}},
        {StyleSelector::of_class("heading"), {.text = {.size = 20.f}}},
        {StyleSelector::of_class("status"), {.color = Color{0.25f, 0.3f, 0.4f, 1}}}};
    if (feedback) {
        result.sheet.rules.push_back(
            {StyleSelector::of_class("control", {.hover = true}), {.border_color = hover_border}});
        result.sheet.rules.push_back(
            {StyleSelector::of_class("control", {.focus = true}), {.border_color = focus_border}});
        result.sheet.rules.push_back(
            {StyleSelector::of_class("control", {.active = true}), {.border_color = active_border}});
        result.sheet.rules.push_back({StyleSelector::of_class("control", {.disabled = true}),
                                      {.border_color = disabled_border, .color = disabled_ink}});
    }
    return result;
}

// Application authors use typed C++ props/defaults and ordinary ordered children.
struct SettingsRowProps {
    std::string label;
    std::string id;
    float gap = 12;
};
ui::Element SettingsRow(SettingsRowProps props, std::vector<ui::Element> children) {
    return ui::Row({ui::Text(std::move(props.label)), ui::Column(std::move(children))},
                   {.id = std::move(props.id), .style = {.gap = props.gap}, .source = form_source});
}
ui::Element Settings(ui::Value<bool> checked, ui::Value<std::string> summary, ui::Value<bool> disabled,
                     std::optional<ui::Element> username = {}, std::vector<ui::Element> footer = {}) {
    std::vector<ui::Element> rows{
        ui::Text("Settings", {.id = "heading"}),
        SettingsRow(
            {"Feature", "feature-row"},
            {ui::Checkbox("Enable feature", checked, "settings.toggle",
                          {.node = {.id = "toggle",
                                    .style = {.padding = Edges{6, 8, 6, 8}, .background = Color{0.2f, 0.35f, 0.6f, 1}},
                                    .source = form_source},
                           .disabled = disabled})}),
        SettingsRow({"Status", "status-row"}, {ui::Text(summary, {.id = "summary", .source = form_source})})};
    if (username) rows.insert(rows.begin() + 2, SettingsRow({"Account", "username-row"}, {*username}));
    for (auto& element : footer) rows.push_back(std::move(element));
    return ui::Column(
        std::move(rows),
        {.id = "settings",
         .style = {.padding = Edges{12, 12, 12, 12}, .gap = 12.f, .background = Color{0.94f, 0.94f, 0.96f, 1}},
         .source = form_source});
}

struct SettingsHost final : CommandHost {
    ui::Session& view;
    Signal<bool> enabled;
    bool feature = false; // Application data belongs to the host.
    unsigned executions = 0;
    SettingsHost(ui::Session& session, Signal<bool> observation) : view(session), enabled(observation) {}
    CommandOutcome execute(const CommandInvocationRecord& invocation) override {
        require(invocation.command == "settings.toggle", "Unexpected command");
        feature = !feature;
        ++executions;
        view.update([&] { enabled.write(feature); });
        return {};
    }
};
struct Snapshot {
    ui::Presentation authored;
    CommandSnapshot commands;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    LayoutResult layout;
    InspectionSnapshot inspection;
    UiDrawList paint;
    SemanticInput semantic() const { return {tree.get(), styles, &layout}; }
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
};
Result<Snapshot> prepare_candidate(ui::Session& view, const ui::Element& form, CommandSnapshot commands,
                                   TextShaper& text, Size logical_viewport = viewport,
                                   const std::map<std::string, Point>& requested_offsets = {},
                                   const SettingsAppearance* appearance = nullptr) {
    auto lowered = view.lower(form, actions);
    if (!lowered) return {std::nullopt, std::move(lowered.diagnostics)};
    auto authored = std::move(*lowered.value);
    auto fail = [&](std::vector<Diagnostic> errors) -> Result<Snapshot> {
        // Layout/paint address preorder nodes; the source adapter addresses
        // document pointers. Translate that host boundary before locating.
        for (auto& error : errors)
            if (error.path.starts_with("/nodes/")) {
                const auto end = error.path.find('/', 7);
                const auto count = (end == std::string::npos ? error.path.size() : end) - 7;
                std::size_t index = 0;
                const auto parsed = std::from_chars(error.path.data() + 7, error.path.data() + 7 + count, index);
                if (parsed.ec == std::errc{} && parsed.ptr == error.path.data() + 7 + count &&
                    index < authored.sources.nodes.size())
                    error.path = authored.sources.nodes[index].pointer +
                                 (end == std::string::npos ? "" : error.path.substr(end));
            }
        const auto mapping = locate_diagnostics(authored.document, authored.sources, errors);
        if (!mapping.empty()) return {std::nullopt, mapping};
        return {std::nullopt, std::move(errors)};
    };
    auto eligible = commands.apply_eligibility(authored.document, actions);
    if (!eligible) return fail(std::move(eligible.diagnostics));
    auto built = UiTree::create(*eligible.value, actions);
    if (!built) return fail(std::move(built.diagnostics));
    auto tree = std::move(*built.value);
    const StyleSheet sheet;
    auto styles = resolve_styles({tree.get(),
                                  appearance ? &appearance->sheet : &sheet,
                                  {},
                                  authored.styles,
                                  appearance ? &appearance->theme : nullptr});
    if (!styles) {
        auto rejected = fail(std::move(styles.diagnostics));
        // Host-authored theme/sheet paths have no document-node address.
        for (auto& error : rejected.diagnostics)
            if (!error.source && (error.path.starts_with("/theme/") || error.path.starts_with("/sheet/")))
                error.source = DiagnosticSource{form_source, DiagnosticOrigin::argument};
        return rejected;
    }
    std::vector<Point> offsets(tree->size());
    for (const auto& [id, offset] : requested_offsets)
        if (const auto owner = tree->find(id)) offsets[owner->index] = offset;
    auto layout = compute_layout({tree.get(), *styles.value, logical_viewport, &text, offsets});
    if (!layout) return fail(std::move(layout.diagnostics));
    auto inspection = capture_inspection({tree.get(), *styles.value, &*layout.value, &authored.sources});
    if (!inspection) return fail(std::move(inspection.diagnostics));
    auto paint = build_paint_list({tree.get(), *styles.value, &*layout.value, &text});
    if (!paint) return fail(std::move(paint.diagnostics));
    return {Snapshot{std::move(authored), std::move(commands), std::move(tree), std::move(*styles.value),
                     std::move(*layout.value), std::move(*inspection.value), std::move(*paint.value)},
            {}};
}
Snapshot prepare(ui::Session& view, const ui::Element& form, CommandSnapshot commands, TextShaper& text) {
    return take(prepare_candidate(view, form, std::move(commands), text));
}

std::string summary(const Snapshot& snapshot) {
    const auto node = *snapshot.tree->find("summary");
    return std::get<std::string>(snapshot.tree->get(node)->properties.at("text"));
}
void verify(const Snapshot& snapshot, bool enabled) {
    const auto expected = enabled ? "Feature enabled" : "Feature disabled";
    require(summary(snapshot) == expected, "State and derived presentation disagree");
    bool found = false;
    for (const auto& semantic : snapshot.inspection.semantics.nodes)
        if (semantic.id == "summary") {
            found = true;
            require(semantic.name == expected, "Semantic summary differs");
        }
    require(found, "Derived summary missing from inspection");
    const auto control = *snapshot.tree->find("toggle");
    const auto& children = snapshot.tree->get(control)->children;
    const auto marker = enabled ? "[x]" : "[ ]";
    require(std::get<std::string>(children[0].properties.at("text")) == marker &&
                std::get<std::string>(children[1].properties.at("text")) == "Enable feature",
            "Controlled checked value or label differs from host state");
    found = false;
    for (const auto& semantic : snapshot.inspection.semantics.nodes)
        if (semantic.id == "toggle") {
            found = true;
            require(semantic.role == SemanticRole::checkbox && semantic.name == "Enable feature" &&
                        semantic.selected == enabled && semantic.enabled && semantic.focusable &&
                        semantic.actions.size() == 1,
                    "Checkbox composition must expose its label, checked state and ordinary activation eligibility");
        }
    require(found, "Checkbox missing from inspection");
    const auto& marker_source = snapshot.inspection.elements[control.index + 1].source;
    require(marker_source && marker_source->property_arguments.at("text") == form_source,
            "Checked marker lost its source origin");
    const auto index = snapshot.tree->find("summary")->index;
    require(snapshot.inspection.elements[index].source &&
                snapshot.inspection.elements[index].source->property_arguments.at("text") == form_source,
            "Source expression missing from inspection");
}
std::vector<ReplayBox> geometry(const Snapshot& snapshot) {
    std::vector<ReplayBox> result;
    for (const auto& box : snapshot.layout.boxes)
        result.push_back(
            {box.node.index, box.parent, box.border_box, box.border, box.padding, box.visible, box.clip, box.scroll});
    return result;
}

// Fixed placeholder metrics and synthetic glyph coverage; no installed fonts.
struct FixtureGlyphs final : GlyphRasterizer {
    std::uint64_t face_revision(FontId font) const override { return font.value == 0 ? 1 : 0; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest& request) override {
        GlyphBitmap bitmap{5, 7, 0, 7, std::vector<std::uint8_t>(35)};
        for (std::size_t i = 0; i < bitmap.coverage.size(); ++i)
            bitmap.coverage[i] = (request.glyph >> (i % 21)) & 1 ? 255 : 0;
        return {std::move(bitmap), {}};
    }
};

struct RejectingShaper final : TextShaper {
    PlaceholderTextShaper fallback;
    bool layout;
    std::string rejected;
    explicit RejectingShaper(bool measure, std::string value = "rejected")
        : layout(measure), rejected(std::move(value)) {}
    Result<TextMetrics> measure(std::string_view value, const TextStyle& style,
                                const TextConstraints& constraints) override {
        if (layout && value == rejected)
            return {std::nullopt, {{"fixture_measure", Severity::error, "", "Injected measurement rejection."}}};
        return fallback.measure(value, style, constraints);
    }
    Result<GlyphRun> shape(std::string_view value, const TextStyle& style,
                           const TextConstraints& constraints) override {
        if (!layout && value == rejected)
            return {std::nullopt, {{"fixture_shape", Severity::error, "", "Injected paint rejection."}}};
        return fallback.shape(value, style, constraints);
    }
};

using Names = std::map<std::string, std::string>;
// Observed names by author ID, with a checkbox's checked state or a text input's value beside its label.
template<class Node> Names named(const std::vector<Node>& nodes) {
    Names values;
    for (const auto& node : nodes)
        if (node.id) values.emplace(*node.id, checked_name(node));
    return values;
}
const InspectionElement& element(const ui::Runtime& app, std::string_view id) {
    return app.inspection().elements[take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)})).index];
}
bool shown(const ui::Runtime& app, std::string_view id) {
    return bool(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}));
}
// The text a Text element presents.
std::string presented_text(const ui::Runtime& app, std::uint32_t index) {
    for (const auto& property : app.inspection().elements[index].properties)
        if (property.name == "text" && property.value) return std::get<std::string>(*property.value);
    throw std::runtime_error("Text element without text");
}
// The username TextInput's presented value and selection, its second and third generated children.
std::pair<std::string, std::string> field_text(const ui::Runtime& app) {
    const auto& parts = element(app, "username").children;
    if (parts.size() != 3) throw std::runtime_error("Username parts differ");
    return {presented_text(app, parts[1]), presented_text(app, parts[2])};
}
std::string selection(const TextEditState& state) {
    return "Selection " + std::to_string(state.anchor) + ":" + std::to_string(state.caret);
}
bool fully_visible(const ui::Runtime& app, std::string_view id) {
    const auto& geometry = *element(app, id).geometry;
    return geometry.clip && intersect(geometry.border_box, *geometry.clip) == geometry.border_box;
}
// A point just inside the control's border box.
Point inside(const ui::Runtime& app, std::string_view id) {
    const auto box = element(app, id).geometry->border_box;
    return {box.origin.x + 1, box.origin.y + 1};
}
// Whether the update ran this one command successfully from this source.
bool ran(const ui::RuntimeUpdate& update, std::string_view command, CommandSource source) {
    return update.executions.size() == 1 && update.executions[0].invocation.command == command &&
           update.executions[0].invocation.source == source &&
           update.executions[0].outcome.status == CommandOutcomeStatus::success;
}
bool ran(const Result<ui::RuntimeUpdate>& update, std::string_view command, CommandSource source) {
    return update && ran(*update.value, command, source);
}
// A replacement a stage rejected, located at the form's expression.
bool located(const Result<ui::RuntimeUpdate>& result) {
    return !result && result.diagnostics.front().source && result.diagnostics.front().source->location == form_source;
}

// Every presentation a scenario's runtime accepted, with its CPU bytes and semantics by author ID. The runtime
// records the session as Replay; played offscreen twice, the recording must reach each of them in order with the
// same bytes and semantics and request the same actions.
class Presented {
public:
    static constexpr float scale = 1.25f;
    // What playback injects: the placeholder text the fixture's shapers measure with, at the capture scale.
    static ReplayEnvironment environment() { return {.scale = scale, .locale = "en"}; }
    explicit Presented(const ui::Runtime& app) : app_(app), extent_(take(capture_extent(app.viewport(), scale))) {}
    Names names() const { return named(app_.inspection().semantics.nodes); }
    // Captures the accepted presentation unless it is the one remembered last, and returns its bytes.
    CapturedImage remember() {
        auto values = names();
        if (paints_.empty() || paints_.back() != app_.frame() || names_.back() != values) {
            paints_.push_back(app_.frame());
            names_.push_back(std::move(values));
            images_.push_back(take(frames_.capture({images_.size(), app_.viewport(), scale, extent_, &app_.frame()})));
        }
        return images_.back();
    }
    // Plays the recording twice, checks it against what was remembered and returns its frame count.
    std::size_t verify(TextShaper& text, const std::vector<std::string>& actions) {
        remember();
        const auto recording = take(app_.recording());
        const auto first = take(run_offscreen({&recording, &text, frames_.backend(), &frames_}));
        const auto repeated = take(run_offscreen({&recording, &text, frames_.backend(), &frames_}));
        require(first == repeated, "Repeated replay or capture differs");
        std::size_t reached = 0;
        for (std::size_t generation = 0; generation < first.output.generations.size() && reached < paints_.size();
             ++generation) {
            if (first.output.generations[generation].paint != paints_[reached]) continue;
            if (std::none_of(first.output.semantics.begin(), first.output.semantics.end(), [&](const auto& observed) {
                    return observed.generation == generation && named(observed.nodes) == names_[reached];
                }))
                continue;
            require(first.frames[generation].image == images_[reached], "Replay CPU bytes differ from accepted ones");
            ++reached;
        }
        require(reached == paints_.size() && first.output.generations.back().paint == app_.frame(),
                "Replay did not reach every accepted presentation in order");
        std::vector<std::string> requested;
        for (const auto& action : first.output.actions) requested.push_back(action.action);
        require(requested == actions, "Replay action order differs");
        return first.frames.size();
    }
    std::size_t size() const noexcept { return paints_.size(); }

private:
    const ui::Runtime& app_;
    CaptureExtent extent_;
    FixtureGlyphs raster_;
    GlyphCache cache_{raster_};
    CpuFrameCapture frames_{&cache_};
    std::vector<UiDrawList> paints_;
    std::vector<Names> names_;
    std::vector<CapturedImage> images_;
};

// A TextInput through the runtime facade: key and text input edit the focused field through its command with
// Change::edited(), and its value, selection and derived summary present together. A stage that rejects an edit,
// a line break in the single-line field, a disabled field and a malformed state change nothing.
void run_username() {
    RejectingShaper text(true, "(none)");
    ui::Runtime app({.viewport = viewport, .text = &text});
    const auto username = app.state("username", take(make_text_edit_state(1, "Ada")));
    const auto disabled = app.state("disabled", false);
    const auto allowed = app.state("allowed", true);
    const auto caption =
        app.computed("summary", [username] { return "User " + username.read().text + "; feature disabled"; });
    unsigned edits = 0;
    require(app.command(ui::Command("settings.toggle", "Toggle feature").run([](ui::Change&) {})) &&
                app.command(ui::Command("settings.edit", "Edit username").enabled(allowed).run([&](ui::Change& change) {
                    if (const auto* edited = change.edited()) {
                        change.set(username, *edited);
                        change.on_accept([&] { ++edits; });
                    }
                })),
            "Username commands rejected");
    take(app.mount(Settings(false, caption, false,
                            ui::TextInput("Username", username, "settings.edit",
                                          {.node = {.id = "username", .source = form_source}, .disabled = disabled}))));
    require(app.record(Presented::environment()).empty(), "Recording did not start");
    Presented presented(app);
    // The field's value, selection and label and the summary derived from it present the accepted state.
    const auto verify_edit = [&] {
        const auto expected = username.read();
        require(field_text(app) == std::pair{expected.text, selection(expected)} &&
                    take(app.semantic("summary")).name == "User " + expected.text + "; feature disabled" &&
                    checked_name(take(app.semantic("username"))) == "Username " + expected.text,
                "Field value, selection, label and summary disagree");
        for (const auto child : element(app, "username").children) {
            const auto& source = app.inspection().elements[child].source;
            require(source && source->property_arguments.at("text") == form_source,
                    "Field projection lost its expression origin");
        }
        return presented.remember();
    };
    verify_edit();
    std::chrono::microseconds time{};
    const auto send = [&](decltype(InputEvent::data) data, CommandSource source = CommandSource::keyboard) {
        const InputEvent event{++time, std::move(data)};
        require(validate(event).empty(), "Invalid normalized input");
        return app.dispatch(event, source);
    };
    for (int i = 0; i < 2; ++i) (void)take(send(FocusNext{}));
    require(app.focused() == "username", "Username focus order differs");
    // Each editing key or text input runs the field's command once and presents its new value and selection.
    const auto expect = [&](decltype(InputEvent::data) data, std::string_view value, std::size_t anchor,
                            std::size_t caret) {
        const auto before = username.read();
        const auto image = presented.remember();
        const auto update = take(send(std::move(data)));
        const auto after = username.read();
        require(update.consumed && ran(update, "settings.edit", CommandSource::keyboard) && after.text == value &&
                    after.anchor == anchor && after.caret == caret && after.revision == before.revision + 1 &&
                    app.focused() == "username",
                "Normalized edit value/selection/revision differs");
        require(verify_edit() != image, "Caret and selection changes must be visible in CPU observations");
    };
    expect(kumihimo::TextInput{"日😀"}, "Ada日😀", 10, 10);
    expect(KeyDown{Key::left}, "Ada日😀", 6, 6);
    expect(KeyDown{Key::left, {.shift = true}}, "Ada日😀", 6, 3);
    expect(kumihimo::TextInput{"本"}, "Ada本😀", 6, 6);
    expect(KeyDown{Key::delete_key}, "Ada本", 6, 6);
    expect(KeyDown{Key::home}, "Ada本", 0, 0);
    expect(KeyDown{Key::right}, "Ada本", 1, 1);
    expect(KeyDown{Key::backspace}, "da本", 0, 0);
    expect(KeyDown{Key::end}, "da本", 5, 5);
    require(edits == 9, "Editing keys were dispatched twice");
    const auto unchanged = username.read();
    // A stage that rejects the edited value keeps the field, its selection and the presentation, and the
    // command's accepted work does not run.
    for (bool measure : {true, false}) {
        expect(KeyDown{Key::home}, unchanged.text, 0, 0);
        expect(KeyDown{Key::end, {.shift = true}}, unchanged.text, 0, unchanged.text.size());
        const auto before = username.read();
        const auto inspection = app.inspection();
        const auto frame = app.frame();
        const auto count = edits;
        text.layout = measure;
        text.rejected = "rejected";
        const auto rejected = send(kumihimo::TextInput{"rejected"});
        text.rejected = "(none)";
        require(located(rejected) && username.read() == before && app.inspection() == inspection &&
                    app.frame() == frame && edits == count && app.focused() == "username",
                "Stage rejection changed the accepted field or lost its source");
        expect(kumihimo::TextInput{unchanged.text}, unchanged.text, unchanged.text.size(), unchanged.text.size());
    }
    // A line break is a failed edit in a single-line field: the command reports it and nothing is staged.
    const auto before_line = username.read();
    const auto line = take(send(kumihimo::TextInput{"\n"}));
    require(line.executions.size() == 1 && line.executions[0].outcome.status == CommandOutcomeStatus::error &&
                username.read() == before_line,
            "A line break entered the single-line field");
    // A disabled command and an authored disabled field refuse focus, activation and text input.
    for (bool authored : {false, true}) {
        take(app.update([&](ui::Change& change) {
            change.set(disabled, authored);
            change.set(allowed, authored);
        }));
        const auto node = take(app.semantic("username"));
        const auto before = username.read();
        require(!node.enabled && !node.focusable && node.actions.empty() && app.focused() != "username" &&
                    !app.activate("username") && take(send(kumihimo::TextInput{"disabled"})).executions.empty() &&
                    username.read() == before,
                "Disabled field semantics, focus or input differ");
        for (int i = 0; i < 3; ++i)
            require(take(send(FocusNext{})).executions.empty() && app.focused() != "username",
                    "Disabled field acquired focus");
        presented.remember();
    }
    take(app.update([&](ui::Change& change) {
        change.set(disabled, false);
        change.set(allowed, true);
    }));
    // A malformed state, a caret inside 本 at bytes 2..5, rejects its replacement where the form composes the field.
    const auto accepted = username.read();
    auto malformed = accepted;
    malformed.caret = 3;
    const auto inspection = app.inspection();
    const auto invalid = app.update([&](ui::Change& change) { change.set(username, malformed); });
    require(located(invalid) && app.inspection() == inspection && username.read() == accepted &&
                accepted.text == unchanged.text && accepted.caret == unchanged.caret,
            "Malformed state replaced the accepted presentation");
    verify_edit();
    const auto frames = presented.verify(text, {});
    std::cout << "Settings TextInput: " << edits
              << " runtime edits, UTF-8 value/selection/summary, staged/line-break/disabled/malformed rejection; "
                 "replay reaches "
              << presented.size() << " accepted frames in " << frames << " deterministic CPU/replay frames\n";
}
struct SettingsData {
    std::string username;
    bool feature = false;
    bool operator==(const SettingsData&) const = default;
};
std::string saved_caption(unsigned count, const SettingsData& settings) {
    return "Saved " + std::to_string(count) + ": " + settings.username +
           (settings.feature ? "; feature enabled" : "; feature disabled");
}
// Injected synchronous application operation. It owns copies, never UI handles
// or references into the editable draft. No filesystem service is involved.
struct SaveObservation {
    std::vector<SettingsData> calls;
    void save(SettingsData settings) { calls.push_back(std::move(settings)); }
};

// Application section IDs are data, separate from runtime handles and text
// selection. Only the selected branch is authored; all draft state is host/session owned.
struct SettingsSections {
    std::vector<std::string> order{"account", "feature", "about"};
    std::string selected = "account";
    bool operator==(const SettingsSections&) const = default;
};
std::vector<Diagnostic> validate_sections(const SettingsSections& sections) {
    const std::set<std::string> known{"account", "feature", "about"};
    const std::set<std::string> unique(sections.order.begin(), sections.order.end());
    if (unique.empty() || unique.size() != sections.order.size() ||
        !std::includes(known.begin(), known.end(), unique.begin(), unique.end()) || !unique.contains(sections.selected))
        return {{"settings_sections",
                 Severity::error,
                 "/sections",
                 "Use a nonempty unique list of account, feature, about and select one of its members.",
                 {},
                 DiagnosticSource{form_source, DiagnosticOrigin::argument}}};
    return {};
}
ui::Element SectionSettings(const SettingsSections& sections, ui::Value<TextEditState> username,
                            ui::Value<bool> enabled, ui::Value<std::string> caption, ui::Value<std::string> saved,
                            bool disabled = false, bool scrolling = false, bool styled = false) {
    auto control = [&](std::string id, bool section = false) {
        return ui::Props{.id = std::move(id),
                         .classes = styled ? (section ? std::vector<std::string>{"control", "section"}
                                                      : std::vector<std::string>{"control"})
                                           : std::vector<std::string>{},
                         .source = form_source};
    };
    std::vector<ui::Element> choices;
    for (const auto& id : sections.order)
        choices.push_back(ui::Button((id == sections.selected ? "* " : "") + id, "settings.section." + id,
                                     {.node = control("section-" + id, true), .disabled = disabled}));
    std::vector<ui::Element> rows{
        ui::Text("Settings", {.id = "heading",
                              .classes = styled ? std::vector<std::string>{"heading"} : std::vector<std::string>{}}),
        ui::Row(std::move(choices), {.id = "sections", .style = {.gap = 12.f}, .source = form_source}),
        ui::Text("Section " + sections.selected, {.id = "selected-section", .source = form_source})};
    if (sections.selected == "account")
        rows.push_back(SettingsRow({"Account", "username-row"}, {ui::TextInput("Username", username, "settings.edit",
                                                                               {.node = control("username")})}));
    else if (sections.selected == "feature")
        rows.push_back(
            SettingsRow({"Feature", "feature-row"},
                        {ui::Checkbox("Enable feature", enabled, "settings.toggle", {.node = control("toggle")})}));
    else
        rows.push_back(ui::Text("Choose Account to edit; Apply saves the whole draft.",
                                {.id = "section-help", .source = form_source}));
    const auto status = [&](std::string id) {
        return ui::Props{.id = std::move(id),
                         .classes = styled ? std::vector<std::string>{"status"} : std::vector<std::string>{},
                         .source = form_source};
    };
    rows.push_back(ui::Text(caption, status("summary")));
    auto apply = control("apply");
    if (styled) apply.style.background = apply_ink;
    rows.push_back(ui::Button("Apply", "settings.apply", {.node = std::move(apply)}));
    rows.push_back(ui::Text(saved, status("save-result")));
    if (styled) rows.push_back(ui::Button("Appearance", "settings.appearance", {.node = control("appearance")}));
    return ui::Column(std::move(rows), {.id = "settings",
                                        .style = {.overflow = scrolling ? Overflow::scroll : Overflow::visible,
                                                  .padding = Edges{12, 12, 12, 12},
                                                  .gap = styled ? std::optional<float>{} : 12.f,
                                                  .background = Color{0.94f, 0.94f, 0.96f, 1}},
                                        .source = form_source});
}

// Sections through the runtime facade: the selected section's branch and the repeated section Buttons are composed
// again for every replacement, keyboard, gamepad, pointer and semantic requests select through the same commands,
// and the draft, saved result and focus survive selection and list replacement. A state rule rejects an invalid
// list; a stage rejection and disabled sections change nothing.
void run_sections() {
    constexpr Size form_viewport{720, 440};
    RejectingShaper text(true, "(none)");
    ui::Runtime app({.viewport = form_viewport, .text = &text});
    SaveObservation saves;
    std::vector<CommandSource> selections; // Sources of accepted selections, in order.
    const auto sections = app.state("sections", SettingsSections{});
    const auto username = app.state("username", take(make_text_edit_state(1, "Ada")));
    const auto enabled = app.state("enabled", false);
    const auto saved = app.state("save-result", std::string("Not saved"));
    const auto disabled = app.state("disabled", false);
    const auto allowed = app.state("allowed", true);
    const auto caption = app.computed("summary", [username, enabled] {
        return "User " + username.read().text + (enabled.read() ? "; feature enabled" : "; feature disabled");
    });
    for (const auto& id : sections.read().order)
        require(bool(app.command(
                    ui::Command("settings.section." + id, id).enabled(allowed).run([&, id](ui::Change& change) {
                        auto next = sections.read();
                        next.selected = id;
                        change.set(sections, std::move(next));
                        change.on_accept([&selections, source = change.source()] { selections.push_back(source); });
                    }))),
                "Section command rejected");
    require(app.command(ui::Command("settings.edit", "Edit username").run([username](ui::Change& change) {
        if (const auto* edited = change.edited()) change.set(username, *edited);
    })) && app.command(ui::Command("settings.toggle", "Toggle feature").run([enabled](ui::Change& change) {
        change.set(enabled, !enabled.read());
    })) && app.command(ui::Command("settings.apply", "Apply settings").run([&](ui::Change& change) {
        const SettingsData draft{username.read().text, enabled.read()};
        change.set(saved, saved_caption(unsigned(saves.calls.size()) + 1, draft));
        change.on_accept([&saves, draft] { saves.save(draft); });
    })),
            "Settings commands rejected");
    // The application's list rule checks every list a change proposes.
    require(app.validate(sections,
                         [](SettingsSections& candidate, ui::Change& change) {
                             if (const auto errors = validate_sections(candidate); !errors.empty())
                                 change.fail(errors[0].code, errors[0].message);
                         })
                .empty(),
            "Section rule rejected");
    take(app.mount(
        [&] { return SectionSettings(sections.read(), username, enabled, caption, saved, disabled.read()); }));
    require(app.record(Presented::environment()).empty(), "Recording did not start");
    Presented presented(app);
    const auto draft = [&] { return SettingsData{username.read().text, enabled.read()}; };
    const auto check = [&] {
        const auto values = presented.names();
        const auto current = sections.read();
        const auto settings = draft();
        require(values.at("selected-section") == "Section " + current.selected &&
                    values.at("summary") ==
                        "User " + settings.username + (settings.feature ? "; feature enabled" : "; feature disabled") &&
                    values.at("save-result") == saved.read(),
                "Section, draft, derived summary or save result differs");
        require(values.contains("username") == (current.selected == "account") &&
                    values.contains("toggle") == (current.selected == "feature") &&
                    values.contains("section-help") == (current.selected == "about"),
                "Conditional branch differs from selection");
        if (current.selected == "account")
            require(values.at("username") == "Username " + settings.username &&
                        field_text(app).second == selection(username.read()),
                    "Restored field observation differs");
        if (current.selected == "feature")
            require(values.at("toggle") == (settings.feature ? "checked Enable feature" : "unchecked Enable feature"),
                    "Restored Checkbox observation differs");
        std::vector<std::string> order;
        for (const auto& element : app.inspection().elements)
            if (element.id && element.id->starts_with("section-") && *element.id != "section-help") {
                const auto id = element.id->substr(8);
                order.push_back(id);
                require(values.at(*element.id) == (id == current.selected ? "* " : "") + id && element.source &&
                            element.source->event_arguments.at("activate") == form_source,
                        "Section identity, marker or origin differs");
            }
        require(order == current.order, "Repeated section order differs");
        if (!saves.calls.empty())
            require(saved.read() == saved_caption(unsigned(saves.calls.size()), saves.calls.back()),
                    "Saved observation differs from owned settings");
        return presented.remember();
    };
    check();
    const auto data = [&] {
        return std::tuple{sections.read(), username.read(), enabled.read(), saves.calls, saved.read(), selections};
    };
    const auto stable = [&] { return std::tuple{data(), app.inspection(), app.frame(), app.focused()}; };
    std::chrono::microseconds time{};
    const auto send = [&](decltype(InputEvent::data) data, CommandSource source = CommandSource::keyboard) {
        const InputEvent event{++time, std::move(data)};
        require(validate(event).empty(), "Invalid normalized input");
        auto update = take(app.dispatch(event, source));
        check();
        return update;
    };
    const auto semantic = [&](const std::string& id) {
        const auto update = take(app.activate(id, CommandSource::agent));
        check();
        return update;
    };
    const auto focused = [&](const char* id) {
        if (app.focused() != id)
            throw std::runtime_error(std::string("Expected focus ") + id + ", got " + app.focused().value_or("<none>"));
    };
    (void)send(FocusNext{});
    focused("section-account");
    for (int i = 0; i < 3; ++i) (void)send(FocusNext{});
    focused("username");
    require(ran(send(kumihimo::TextInput{"本"}), "settings.edit", CommandSource::keyboard), "Section edit failed");
    const auto retained_edit = username.read();
    for (int i = 0; i < 2; ++i) (void)send(FocusPrevious{});
    focused("section-feature");
    const auto account_image = presented.remember();
    require(ran(send(Activate{}), "settings.section.feature", CommandSource::keyboard), "Keyboard selection failed");
    focused("section-feature");
    require(presented.remember() != account_image, "Conditional content absent from CPU capture");
    for (int i = 0; i < 2; ++i) (void)send(FocusNext{});
    focused("toggle");
    require(ran(send(Activate{}), "settings.toggle", CommandSource::keyboard), "Toggle failed");
    (void)send(FocusNext{});
    require(ran(send(Activate{}), "settings.apply", CommandSource::keyboard), "Apply failed");
    focused("apply");
    require(draft() == SettingsData{"Ada本", true} && saves.calls == std::vector<SettingsData>{draft()},
            "Section draft or save differs");
    for (int i = 0; i < 2; ++i) (void)send(FocusPrevious{});
    focused("section-about");
    require(ran(send(Activate{}, CommandSource::gamepad), "settings.section.about", CommandSource::gamepad),
            "Gamepad selection failed");
    focused("section-about");
    const auto saved_state = std::tuple{username.read(), draft(), saves.calls, saved.read()};
    // A press focuses the section it presses and selects nothing until its release.
    const auto point = inside(app, "section-account");
    const auto before_press = data();
    require(send(PointerDown{{1}, point}, CommandSource::pointer).executions.empty() && data() == before_press,
            "Section pointer press selected");
    focused("section-account");
    require(
        ran(send(PointerUp{{1}, point}, CommandSource::pointer), "settings.section.account", CommandSource::pointer),
        "Section pointer release did not select once");
    require(ran(semantic("section-feature"), "settings.section.feature", CommandSource::agent),
            "Semantic selection failed");
    focused("section-account");
    require(std::tuple{username.read(), draft(), saves.calls, saved.read()} == saved_state,
            "Selection changed draft or saved settings");
    require(selections == std::vector{CommandSource::keyboard, CommandSource::gamepad, CommandSource::pointer,
                                      CommandSource::agent},
            "Section routes did not share ordinary commands");
    // A stage that rejects the About branch keeps the accepted selection and presentation.
    for (bool measure : {true, false}) {
        const auto before = stable();
        text.layout = measure;
        text.rejected = "Section about";
        const auto rejected = app.activate("section-about", CommandSource::agent);
        text.rejected = "(none)";
        require(located(rejected) && stable() == before,
                "Rejected selection changed accepted state or lost located diagnostics");
    }
    (void)semantic("section-about");
    (void)semantic("section-account");
    for (int i = 0; i < 8 && app.focused() != "username"; ++i) (void)send(FocusNext{});
    focused("username");
    // List replacements keep the draft and the focused control by author ID; the list rule rejects invalid ones.
    const auto replace_list = [&](SettingsSections candidate, bool valid) {
        const auto before = stable();
        const auto replaced = app.update([&](ui::Change& change) { change.set(sections, candidate); });
        if (!valid) {
            require(!replaced && replaced.diagnostics.front().code == "settings_sections" && stable() == before,
                    "Invalid section list changed accepted state");
            return;
        }
        require(replaced && sections.read() == candidate, "Section list replacement failed");
        check();
        require(std::tuple{username.read(), draft(), saves.calls, saved.read()} == saved_state,
                "List replacement changed host observations");
    };
    replace_list({{"about", "account", "feature"}, "account"}, true);
    focused("username");
    replace_list({{"account", "feature"}, "account"}, true);
    focused("username");
    replace_list({{"feature"}, "feature"}, true);
    focused("toggle");
    replace_list({{"account", "feature", "about"}, "feature"}, true);
    focused("toggle");
    (void)semantic("section-account");
    focused("username");
    require(username.read() == retained_edit, "Removed/reinserted Account lost its edit state");
    for (const auto& invalid : std::vector<SettingsSections>{
             {{}, "account"}, {{"account", "account"}, "account"}, {{"unknown"}, "unknown"}, {{"account"}, "about"}})
        replace_list(invalid, false);
    // A disabled command and authored disabled sections refuse every route.
    const auto before_rejections = std::tuple{data(), presented.names(), app.frame()};
    for (bool authored : {false, true}) {
        take(app.update([&](ui::Change& change) {
            change.set(disabled, authored);
            change.set(allowed, authored);
        }));
        for (const auto& id : sections.read().order) {
            const auto owner = "section-" + id;
            const auto node = take(app.semantic(owner));
            const auto at = inside(app, owner);
            require(!node.enabled && !node.focusable && node.actions.empty() && !app.activate(owner) &&
                        !app.press_target(at) &&
                        send(PointerDown{{2}, at}, CommandSource::pointer).executions.empty() &&
                        send(PointerUp{{2}, at}, CommandSource::pointer).executions.empty() &&
                        (authored || !app.invoke("settings.section." + id)),
                    "Disabled section resolved or clicked");
        }
        for (int i = 0; i < 6; ++i)
            require(send(FocusNext{}).executions.empty() && !app.focused().value_or("").starts_with("section-"),
                    "Disabled section focused");
    }
    take(app.update([&](ui::Change& change) {
        change.set(disabled, false);
        change.set(allowed, true);
    }));
    check();
    require(std::tuple{data(), presented.names(), app.frame()} == before_rejections,
            "Rejected section request changed host or reactive state");
    const auto frames =
        presented.verify(text, {"settings.section.feature", "settings.toggle", "settings.apply",
                                "settings.section.about", "settings.section.account", "settings.section.feature",
                                "settings.section.about", "settings.section.account", "settings.section.account"});
    std::cout << "Settings sections: repeated/conditional composition, four selection routes, draft/save/focus "
                 "retention, list rule and rejection; replay reaches "
              << presented.size() << " accepted frames in " << frames << " deterministic CPU/replay frames\n";
}

// Scrolling through the runtime facade: the application composition only declares overflow on its root Column. The
// runtime keeps the offset under that author ID, clamps it when a branch gets shorter and reveals the focused
// control after focus moves and commands, but not after a wheel. The styled variant adds the application's
// classes, sheet and theme, and its Appearance command switches between the comfortable and compact looks.
void run_scrolling(bool styled = false) {
    constexpr Size form_viewport{720, 160};
    RejectingShaper text(true, "(none)");
    const auto comfortable = appearance(false);
    ui::Runtime app({.viewport = form_viewport,
                     .text = &text,
                     .sheet = styled ? &comfortable.sheet : nullptr,
                     .theme = styled ? &comfortable.theme : nullptr});
    SaveObservation saves;
    std::optional<SettingsAppearance> malformed; // What the next Appearance request proposes instead.
    const auto sections = app.state("sections", SettingsSections{});
    const auto username = app.state("username", take(make_text_edit_state(1, "Ada")));
    const auto enabled = app.state("enabled", false);
    const auto saved = app.state("save-result", std::string("Not saved"));
    const auto compact = app.state("compact", false);
    const auto allowed = app.state("allowed", true);
    const auto caption = app.computed("summary", [username, enabled] {
        return "User " + username.read().text + (enabled.read() ? "; feature enabled" : "; feature disabled");
    });
    for (const auto& id : sections.read().order)
        require(bool(app.command(ui::Command("settings.section." + id, id).run([sections, id](ui::Change& change) {
                    auto next = sections.read();
                    next.selected = id;
                    change.set(sections, std::move(next));
                }))),
                "Section command rejected");
    require(
        app.command(ui::Command("settings.edit", "Edit username").run([username](ui::Change& change) {
            if (const auto* edited = change.edited()) change.set(username, *edited);
        })) &&
            app.command(ui::Command("settings.toggle", "Toggle feature").run([enabled](ui::Change& change) {
                change.set(enabled, !enabled.read());
            })) &&
            app.command(ui::Command("settings.apply", "Apply settings").enabled(allowed).run([&](ui::Change& change) {
                const SettingsData draft{username.read().text, enabled.read()};
                change.set(saved, saved_caption(unsigned(saves.calls.size()) + 1, draft));
                change.on_accept([&saves, draft] { saves.save(draft); });
            })) &&
            app.command(
                ui::Command("settings.appearance", "Change appearance").enabled(allowed).run([&](ui::Change& change) {
                    const bool next = !compact.read();
                    auto look = malformed ? *malformed : appearance(next);
                    change.set(compact, next);
                    change.sheet(std::move(look.sheet));
                    change.theme(std::move(look.theme));
                })),
        "Settings commands rejected");
    take(app.mount(
        [&] { return SectionSettings(sections.read(), username, enabled, caption, saved, false, true, styled); }));
    require(app.record(Presented::environment()).empty(), "Recording did not start");
    Presented presented(app);
    const auto box = [&] { return *app.scroll("settings"); };
    const auto offset = [&] { return box().geometry.offset; };
    const auto limit = [&] {
        const auto scroll = box();
        return Point{scroll.geometry.extent.width - scroll.viewport.width,
                     scroll.geometry.extent.height - scroll.viewport.height};
    };
    const auto draft = [&] { return SettingsData{username.read().text, enabled.read()}; };
    const auto data = [&] {
        return std::tuple{sections.read(), username.read(), enabled.read(), saves.calls, saved.read(), compact.read()};
    };
    const auto stable = [&] { return std::tuple{data(), app.inspection(), app.frame(), app.focused()}; };
    // Each accepted view clips to the root's padding box at a clamped offset and presents the draft and save result;
    // the styled variant resolves the accepted look's theme, shared control rule and instance precedence.
    const auto verify_view = [&] {
        const auto& root = element(app, "settings");
        require(root.geometry->border_box == Rect{{0, 0}, form_viewport} && root.geometry->scroll == box().geometry &&
                    offset().y >= 0 && offset().y <= limit().y,
                "Scroll viewport, accepted offset or clamping differs");
        for (const auto& element : app.inspection().elements)
            if (&element != &root && element.geometry)
                require(element.geometry->clip == std::optional<Rect>{root.geometry->padding_box},
                        "Descendant lost scroll clip");
        const auto names = presented.names();
        const auto settings = draft();
        require(names.at("summary") ==
                        "User " + settings.username + (settings.feature ? "; feature enabled" : "; feature disabled") &&
                    names.at("selected-section") == "Section " + sections.read().selected &&
                    names.at("save-result") == saved.read() &&
                    (saves.calls.empty()
                         ? saved.read() == "Not saved"
                         : saved.read() == saved_caption(unsigned(saves.calls.size()), saves.calls.back())),
                "Scrolled selection, edit or owned save result differs from inspection");
        if (styled) {
            const auto small = compact.read();
            const auto style = [&](std::string_view id) -> const ResolvedStyle& { return element(app, id).style; };
            const auto body = small ? 14.f : 16.f;
            const auto ink = small ? Color{0.1f, 0.15f, 0.2f, 1} : Color{0.2f, 0.2f, 0.25f, 1};
            const auto surface = small ? Color{0.85f, 0.9f, 0.95f, 1} : Color{0.95f, 0.95f, 0.98f, 1};
            require(style("settings").text.size == body && style("settings").gap == (small ? 8.f : 12.f) &&
                        style("heading").text.size == 20 && style("heading").color == ink &&
                        style("summary").color == Color{0.25f, 0.3f, 0.4f, 1} &&
                        style("save-result").color == style("summary").color,
                    "Shared typography, inheritance or theme spacing differs from inspection");
            for (const auto id :
                 {"section-account", "section-feature", "section-about", "username", "toggle", "apply", "appearance"}) {
                if (!shown(app, id)) continue;
                const auto& owner = element(app, id);
                const auto& resolved = owner.style;
                require(resolved.text.size == body && resolved.color == ink &&
                            resolved.padding == (small ? Edges{2, 2, 2, 2} : Edges{4, 4, 4, 4}) &&
                            resolved.border == Edges{1, 1, 1, 1} &&
                            resolved.border_color == Color{0.35f, 0.4f, 0.5f, 1} && resolved.corner_radius == 4 &&
                            resolved.background == (std::string_view(id) == "apply" ? apply_ink : surface),
                        "Theme, shared control rule and instance precedence differ");
                if (std::string_view(id).starts_with("section-"))
                    require(resolved.text.weight == 600, "Section style was not composed with control style");
                for (const auto child : owner.children)
                    require(app.inspection().elements[child].style.text == resolved.text &&
                                app.inspection().elements[child].style.color == ink,
                            "Generated control labels lost inherited typography");
            }
        }
        presented.remember();
    };
    std::chrono::microseconds time{};
    const auto send = [&](decltype(InputEvent::data) data, CommandSource source = CommandSource::keyboard) {
        const InputEvent event{++time, std::move(data)};
        require(validate(event).empty(), "Invalid normalized input");
        auto update = take(app.dispatch(event, source));
        verify_view();
        return update;
    };
    const auto semantic = [&](std::string_view id) {
        auto update = take(app.activate(id, CommandSource::agent));
        verify_view();
        return update;
    };
    const auto wheel = [&](float delta) {
        const auto focus = app.focused();
        const auto update = send(Scroll{{16, 16}, {0, delta}}, CommandSource::pointer);
        require(update.executions.empty() && app.focused() == focus, "A wheel ran a command or moved focus");
    };
    require(!fully_visible(app, "username") && !fully_visible(app, "apply") && offset() == Point{} &&
                element(app, "apply").geometry->border_box.origin.y > form_viewport.height,
            "Constrained fixture must require scrolling to reach lower controls");
    require(app.press_target(inside(app, "apply")) != "apply", "Clipped Apply remained pressable");
    verify_view();
    wheel(48);
    require(offset() == Point{0, 48}, "Wheel did not apply exact normalized delta");
    // Navigation reveals each focused control.
    const auto navigate = [&](decltype(InputEvent::data) data, const char* id) {
        require(send(std::move(data)).executions.empty() && app.focused() == id && fully_visible(app, id),
                "Logical navigation did not reveal the focused control");
    };
    for (const auto id : {"section-account", "section-feature", "section-about", "username"}) navigate(FocusNext{}, id);
    require(ran(send(kumihimo::TextInput{"本"}), "settings.edit", CommandSource::keyboard), "Scrolled edit failed");
    const auto retained_username = username.read();
    if (styled) {
        const auto before = std::tuple{sections.read(), draft(), saves.calls, saved.read()};
        const auto extent = box().geometry.extent;
        require(ran(semantic("appearance"), "settings.appearance", CommandSource::agent) && compact.read() &&
                    box().geometry.extent.height < extent.height && fully_visible(app, "username") &&
                    app.focused() == "username" &&
                    std::tuple{sections.read(), draft(), saves.calls, saved.read()} == before,
                "Compact theme lost edit/focus/data or did not change content geometry");
        require(ran(semantic("appearance"), "settings.appearance", CommandSource::agent) && !compact.read() &&
                    box().geometry.extent == extent && fully_visible(app, "username"),
                "Comfortable theme did not restore geometry and reveal focus");
    }
    navigate(FocusNext{}, "apply");
    require(ran(send(Activate{}, CommandSource::gamepad), "settings.apply", CommandSource::gamepad) &&
                saves.calls == std::vector<SettingsData>{{"Ada本", false}},
            "Scrolled Apply did not save draft");
    require(app.press_target(inside(app, "apply")) == "apply", "Revealed Apply hit geometry disagrees with its owner");
    wheel(4096);
    require(offset() == limit(), "Wheel did not clamp at bottom");
    const auto saved_state = std::tuple{username.read(), draft(), saves.calls, saved.read()};
    // A stage that rejects the summary keeps the accepted offset, presentation and save.
    for (bool measure : {true, false}) {
        const auto before = stable();
        text.layout = measure;
        text.rejected = "User Ada本; feature disabled";
        const auto scrolled = app.dispatch({++time, Scroll{{16, 16}, {0, -48}}}, CommandSource::pointer);
        const auto applied = app.activate("apply", CommandSource::agent);
        text.rejected = "(none)";
        require(located(scrolled) && located(applied) && stable() == before,
                "Rejected scroll or Apply changed accepted state or lost source");
    }
    const auto account_bottom = offset();
    require(ran(semantic("section-about"), "settings.section.about", CommandSource::agent) &&
                offset().y < account_bottom.y && offset() == limit() && fully_visible(app, "apply"),
            "Shorter branch did not clamp retained bottom offset");
    (void)semantic("section-account");
    require(std::tuple{username.read(), draft(), saves.calls, saved.read()} == saved_state,
            "Branch replacement changed retained settings");
    wheel(-4096);
    require(offset() == Point{} && std::tuple{username.read(), draft(), saves.calls, saved.read()} == saved_state,
            "Wheel changed draft or save");
    navigate(FocusPrevious{}, "username");
    require(ran(semantic("section-feature"), "settings.section.feature", CommandSource::agent) &&
                sections.read().selected == "feature" && username.read() == retained_username &&
                app.focused() == "toggle" && fully_visible(app, "toggle"),
            "Feature replacement lost edit state or focus reveal");
    require(ran(send(Activate{}), "settings.toggle", CommandSource::keyboard), "Toggle failed");
    navigate(FocusNext{}, "apply");
    require(ran(send(Activate{}), "settings.apply", CommandSource::keyboard) && saves.calls.size() == 2 &&
                saves.calls.back() == SettingsData{"Ada本", true},
            "Feature Apply saved wrong draft");
    wheel(4096);
    const auto prior_offset = offset();
    require(ran(semantic("section-about"), "settings.section.about", CommandSource::agent) &&
                offset().y <= prior_offset.y && offset().y <= limit().y && fully_visible(app, "apply"),
            "Shorter About content did not clamp/reveal retained offset");
    require(ran(semantic("section-account"), "settings.section.account", CommandSource::agent) &&
                username.read() == retained_username && draft() == SettingsData{"Ada本", true} &&
                saves.calls.size() == 2 && fully_visible(app, "apply"),
            "Account restoration lost retained edit/draft/save observations");
    std::vector<std::string> actions{"settings.appearance",     "settings.appearance",      "settings.apply",
                                     "settings.section.about",  "settings.section.account", "settings.section.feature",
                                     "settings.toggle",         "settings.apply",           "settings.section.about",
                                     "settings.section.account"};
    if (!styled) actions.erase(actions.begin(), actions.begin() + 2);
    if (styled) {
        const auto retained = std::tuple{sections.read(), username.read(), draft(), saves.calls, saved.read()};
        const auto previous_offset = offset();
        const auto extent = box().geometry.extent;
        require(ran(semantic("appearance"), "settings.appearance", CommandSource::agent) && compact.read() &&
                    offset().y <= previous_offset.y && box().geometry.extent.height < extent.height &&
                    fully_visible(app, "apply") && app.focused() == "apply" &&
                    std::tuple{sections.read(), username.read(), draft(), saves.calls, saved.read()} == retained,
                "Saved draft or Apply focus did not survive compact theme and offset clamping");
        // A look a stage rejects keeps the accepted look, presentation, focus and data.
        for (int invalid = 0; invalid < 3; ++invalid) {
            auto broken = appearance(false);
            if (invalid == 0) broken.theme.variables[0].value = ThemeValue{Color{1, 0, 0, 1}};
            if (invalid == 1) broken.theme.variables[0].value = ThemeValue{0.f};
            if (invalid == 2) broken.sheet.rules[0].declarations.corner_radius = -1.f;
            malformed = std::move(broken);
            const auto before = stable();
            const auto rejected = app.activate("appearance", CommandSource::agent);
            malformed.reset();
            require(!rejected && rejected.diagnostics.front().code == (invalid == 0 ? "theme_type" : "out_of_range") &&
                        rejected.diagnostics.front().path.starts_with(invalid == 2 ? "/sheet/rules/0/declarations/"
                                                                                   : "/theme/defaults/rules/0/") &&
                        stable() == before,
                    "Invalid appearance lost its field path or changed the accepted presentation");
        }
        for (bool measure : {true, false}) {
            const auto before = stable();
            text.layout = measure;
            text.rejected = "User Ada本; feature enabled";
            const auto rejected = app.activate("appearance", CommandSource::agent);
            text.rejected = "(none)";
            require(located(rejected) && stable() == before, "Rejected appearance changed the accepted presentation");
        }
        require(ran(semantic("appearance"), "settings.appearance", CommandSource::agent) && !compact.read() &&
                    std::tuple{sections.read(), username.read(), draft(), saves.calls, saved.read()} == retained &&
                    fully_visible(app, "apply"),
                "Fresh appearance retry changed saved draft or lost focus reveal");
        // Keyboard, gamepad, pointer and semantic requests share the Appearance command.
        navigate(FocusNext{}, "appearance");
        require(ran(send(Activate{}), "settings.appearance", CommandSource::keyboard) &&
                    ran(send(Activate{}, CommandSource::gamepad), "settings.appearance", CommandSource::gamepad),
                "Logical Appearance requests failed");
        const auto point = inside(app, "appearance");
        require(send(PointerDown{{1}, point}, CommandSource::pointer).executions.empty() &&
                    ran(send(PointerUp{{1}, point}, CommandSource::pointer), "settings.appearance",
                        CommandSource::pointer) &&
                    ran(semantic("appearance"), "settings.appearance", CommandSource::agent),
                "Appearance pointer or semantic owner differs");
        require(!compact.read() &&
                    std::tuple{sections.read(), username.read(), draft(), saves.calls, saved.read()} == retained &&
                    fully_visible(app, "appearance"),
                "Appearance input routes changed data or failed to reveal focused control");
        for (const auto action : {"settings.appearance", "settings.appearance", "settings.appearance",
                                  "settings.appearance", "settings.appearance", "settings.appearance"})
            actions.push_back(action);
    }
    const auto before_rejections = stable();
    const auto infinite =
        app.dispatch({++time, Scroll{{16, 16}, {0, std::numeric_limits<float>::infinity()}}}, CommandSource::pointer);
    require(!infinite && infinite.diagnostics.front().code == "invalid_number" && stable() == before_rejections,
            "Nonfinite wheel accepted");
    // A disabled command disables Apply and Appearance on every route.
    const auto before_disabled = std::tuple{data(), presented.names(), app.frame()};
    take(app.update([&](ui::Change& change) { change.set(allowed, false); }));
    verify_view();
    for (const auto id : {"apply", "appearance"}) {
        if (!shown(app, id)) continue;
        const auto node = take(app.semantic(id));
        const auto at = inside(app, id);
        require(!node.enabled && !node.focusable && node.actions.empty() && app.focused() != id &&
                    !app.activate(id, CommandSource::agent) && !app.invoke(std::string("settings.") + id) &&
                    app.press_target(at) != id &&
                    send(PointerDown{{1}, at}, CommandSource::pointer).executions.empty() &&
                    send(PointerUp{{1}, at}, CommandSource::pointer).executions.empty(),
                "Disabled scrolled control resolved, focused or clicked");
    }
    take(app.update([&](ui::Change& change) { change.set(allowed, true); }));
    verify_view();
    require(std::tuple{data(), presented.names(), app.frame()} == before_disabled,
            "Invalid scroll or disabled request changed accepted observations");
    const auto frames = presented.verify(text, actions);
    std::cout << (styled ? "Settings reusable styles: " : "Settings scrolling: ")
              << "lower controls reachable, clamped runtime offsets, retained draft/save, staged rejection; replay "
                 "reaches "
              << presented.size() << " accepted frames in " << frames << " deterministic CPU/replay frames\n";
}

// Interaction feedback through the runtime facade: the application declares hover, focus, active and
// disabled rules for its control class, and the runtime restyles the accepted tree for pointer and focus
// state and carries that state into replacements. Appearance replaces the runtime's sheet and theme.
void run_feedback() {
    constexpr Size form_viewport{720, 160};
    const auto look = appearance(false, true);
    RejectingShaper text(true, "(none)");
    ui::Runtime app({.viewport = form_viewport, .text = &text, .sheet = &look.sheet, .theme = &look.theme});
    const SettingsSections order;
    SaveObservation saves;
    unsigned appearances = 0;
    std::optional<SettingsAppearance> malformed; // What the next Appearance request proposes instead.
    const auto compact = app.state("compact", false);
    const auto username = app.state("username", take(make_text_edit_state(1, "Ada")));
    const auto enabled = app.state("enabled", false);
    const auto selected = app.state("section", order.selected);
    const auto saved = app.state("save-result", std::string("Not saved"));
    const auto allowed = app.state("allowed", true);
    const auto caption = app.computed("summary", [username, enabled] {
        return "User " + username.read().text + (enabled.read() ? "; feature enabled" : "; feature disabled");
    });
    for (const auto& id : order.order)
        require(bool(app.command(ui::Command("settings.section." + id, id).run([selected, id](ui::Change& change) {
                    change.set(selected, id);
                }))),
                "Section command rejected");
    require(
        app.command(ui::Command("settings.edit", "Edit username").run([username](ui::Change& change) {
            if (const auto* edited = change.edited()) change.set(username, *edited);
        })) &&
            app.command(ui::Command("settings.toggle", "Toggle feature").run([enabled](ui::Change& change) {
                change.set(enabled, !enabled.read());
            })) &&
            app.command(ui::Command("settings.apply", "Apply settings").enabled(allowed).run([&](ui::Change& change) {
                const SettingsData draft{username.read().text, enabled.read()};
                change.set(saved, saved_caption(unsigned(saves.calls.size()) + 1, draft));
                change.on_accept([&saves, draft] { saves.save(draft); });
            })) &&
            app.command(
                ui::Command("settings.appearance", "Change appearance").enabled(allowed).run([&](ui::Change& change) {
                    const bool next = !compact.read();
                    auto styles = malformed ? *malformed : appearance(next, true);
                    change.set(compact, next);
                    change.sheet(std::move(styles.sheet));
                    change.theme(std::move(styles.theme));
                    change.on_accept([&] { ++appearances; });
                })),
        "Settings commands rejected");
    take(app.mount([&] {
        SettingsSections sections;
        sections.selected = selected.read();
        return SectionSettings(sections, username, enabled, caption, saved, false, true, true);
    }));

    const auto element = [&](std::string_view id) -> const InspectionElement& {
        return app.inspection().elements[take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)})).index];
    };
    const auto border = [&](std::string_view id) { return element(id).style.border_color; };
    // A point inside the generated label of a control, so the hover reaches the control through its ancestry.
    const auto label_point = [&](std::string_view id) {
        const auto& label = app.inspection().elements[element(id).children.front()];
        const auto box = label.geometry->border_box;
        return Point{box.origin.x + 1, box.origin.y + 1};
    };
    const auto fully_visible = [&](std::string_view id) {
        const auto& geometry = *element(id).geometry;
        return geometry.clip && intersect(geometry.border_box, *geometry.clip) == geometry.border_box;
    };
    constexpr Color idle_border{0.35f, 0.4f, 0.5f, 1};
    // Only the border color and ink change with interaction; spacing, typography and the theme's and Apply's
    // backgrounds keep their ordinary precedence, and generated labels inherit their owner's ink. The theme
    // variables are those of the accepted look.
    const auto verify_controls = [&] {
        const bool small = compact.read();
        const auto surface = small ? Color{0.85f, 0.9f, 0.95f, 1} : Color{0.95f, 0.95f, 0.98f, 1};
        const auto ink = small ? Color{0.1f, 0.15f, 0.2f, 1} : Color{0.2f, 0.2f, 0.25f, 1};
        const auto padding = small ? Edges{2, 2, 2, 2} : Edges{4, 4, 4, 4};
        for (const auto id :
             {"section-account", "section-feature", "section-about", "username", "toggle", "apply", "appearance"}) {
            if (!resolve_target(app.inspection(), AuthorIdTarget{id})) continue;
            const auto& owner = element(id);
            const auto& style = owner.style;
            const bool off = !app.inspection().semantics.nodes[*owner.semantic].enabled;
            require(style.border == Edges{1, 1, 1, 1} && style.padding == padding &&
                        style.text.size == (small ? 14 : 16) && style.corner_radius == 4 &&
                        style.color == (off ? disabled_ink : ink) &&
                        style.background == (std::string_view(id) == "apply" ? apply_ink : surface),
                    "Interaction rules changed more than border color and ink");
            for (const auto child : owner.children)
                require(app.inspection().elements[child].style.color == style.color &&
                            app.inspection().elements[child].style.border_color != focus_border,
                        "Generated labels must inherit ink and never take their owner's focus border");
        }
    };
    verify_controls();
    std::chrono::microseconds time{};
    const auto send = [&](decltype(InputEvent::data) data, CommandSource source = CommandSource::pointer) {
        return app.dispatch({++time, std::move(data)}, source);
    };

    // Logical navigation reveals username and gives only it the focus border.
    for (int i = 0; i < 4; ++i) (void)take(send(FocusNext{}, CommandSource::keyboard));
    require(app.focused() == "username" && fully_visible("username") && border("username") == focus_border &&
                border("section-account") == idle_border,
            "Navigation must reveal username and give only it the focus border");
    verify_controls();

    // A wheel keeps focus where it is; the pointer then stays over the Appearance label.
    (void)take(send(Scroll{{16, 16}, {0, 4096}}));
    require(fully_visible("appearance") && app.focused() == "username", "Wheel must reach Appearance and keep focus");
    const auto generation = app.inspection().generation;
    const auto offset = app.scroll("settings")->geometry.offset;
    const auto data = [&] {
        return std::tuple{username.read(), enabled.read(), selected.read(), saved.read(), saves.calls, appearances};
    };
    const auto retained = data();
    const auto point = label_point("appearance");
    // Feedback restyles the same tree: geometry, offset and application data stay.
    const auto feed = [&](decltype(InputEvent::data) event) {
        const auto update = take(send(std::move(event)));
        require(update.executions.empty() && app.inspection().generation == generation &&
                    app.scroll("settings")->geometry.offset == offset && data() == retained,
                "Feedback must restyle the accepted tree without running a command or changing data");
        verify_controls();
        return update;
    };
    FixtureGlyphs raster;
    GlyphCache cache(raster);
    CpuFrameCapture frames(&cache);
    const auto extent = take(capture_extent(form_viewport, 1));
    const auto capture = [&] { return take(frames.capture({0, form_viewport, 1, extent, &app.frame()})); };
    const auto unhovered = capture();
    require(feed(PointerMove{{7}, point}).replaced && border("appearance") == hover_border &&
                border("username") == focus_border && capture() != unhovered && capture() == capture(),
            "Hovering a generated label must restyle its owner, keep focus styling and repaint deterministically");
    // A press focuses Appearance and outranks focus; it is active only while the pointer is over it.
    (void)feed(PointerDown{{7}, point});
    require(app.focused() == "appearance" && border("appearance") == active_border && border("username") == idle_border,
            "A press must focus its control and show it active");
    (void)feed(PointerMove{{7}, {-1, -1}});
    require(border("appearance") == focus_border, "A press away from its control must not show it active");
    (void)feed(PointerMove{{7}, point});
    require(border("appearance") == active_border, "A returning press must show its control active again");
    (void)feed(PointerCancel{{7}});
    require(border("appearance") == focus_border && feed(PointerUp{{7}, point}).executions.empty(),
            "A cancelled press must not activate its control");

    // Paint rejection keeps the accepted presentation, pointer state and focus. Feedback changes only border color
    // and ink, so the press keeps the accepted layout and measures nothing; the runtime checks reject a measurement
    // through feedback that changes geometry.
    const auto summary_text = "User Ada; feature disabled";
    {
        const auto before = app.inspection();
        const auto frame = app.frame();
        text.layout = false;
        text.rejected = summary_text;
        const auto rejected = send(PointerDown{{7}, point});
        text.rejected = "(none)";
        require(!rejected && rejected.diagnostics.front().source &&
                    rejected.diagnostics.front().source->location == form_source && app.inspection() == before &&
                    app.frame() == frame && app.focused() == "appearance",
                "Rejected feedback changed the accepted presentation or lost its source");
    }
    // The press was rejected, so a release alone runs nothing; a fresh press and release run the command once.
    require(feed(PointerUp{{7}, point}).executions.empty(), "A rejected press must not activate on release");
    (void)feed(PointerDown{{7}, point});
    const auto comfortable_extent = app.scroll("settings")->geometry.extent;
    const auto released = take(send(PointerUp{{7}, point}));
    require(released.executions.size() == 1 && released.executions[0].invocation.command == "settings.appearance" &&
                appearances == 1 && app.inspection().generation != generation && app.focused() == "appearance" &&
                border("appearance") == focus_border,
            "A release must run the command once and the replacement must keep focus styling");

    // The replacement resolves with the compact sheet and theme: the content gets shorter, the focused control
    // stays in view and the application data stays. Feedback then resolves with the compact sheet.
    require(compact.read() && app.scroll("settings")->geometry.extent.height < comfortable_extent.height &&
                fully_visible("appearance") && username.read() == std::get<0>(retained) && saves.calls.empty(),
            "Appearance must switch to the compact look and keep focus in view and the application data");
    verify_controls();
    require(take(send(PointerMove{{7}, label_point("apply")})).replaced && border("apply") == hover_border &&
                border("appearance") == focus_border,
            "Feedback after Appearance must resolve with the compact sheet");

    // A look a stage rejects keeps the accepted look, presentation, focus and data; nothing deferred runs.
    for (int invalid = 0; invalid < 3; ++invalid) {
        auto broken = appearance(false, true);
        if (invalid == 0) broken.theme.variables[0].value = ThemeValue{Color{1, 0, 0, 1}};
        if (invalid == 1) broken.theme.variables[0].value = ThemeValue{0.f};
        if (invalid == 2) broken.sheet.rules[0].declarations.corner_radius = -1.f;
        malformed = std::move(broken);
        const auto before = app.inspection();
        const auto frame = app.frame();
        const auto rejected = app.activate("appearance");
        malformed.reset();
        require(!rejected && rejected.diagnostics.front().code == (invalid == 0 ? "theme_type" : "out_of_range") &&
                    rejected.diagnostics.front().path.starts_with(invalid == 2 ? "/sheet/rules/0/declarations/"
                                                                               : "/theme/defaults/rules/0/") &&
                    compact.read() && appearances == 1 && app.inspection() == before && app.frame() == frame &&
                    app.focused() == "appearance",
                "A rejected look lost its field path or changed the accepted presentation");
    }
    verify_controls();
    // A fresh request switches back to the comfortable look.
    require(take(app.activate("appearance")).replaced && !compact.read() && appearances == 2 &&
                app.scroll("settings")->geometry.extent == comfortable_extent && fully_visible("appearance") &&
                app.focused() == "appearance",
            "A fresh Appearance request must restore the comfortable look and keep focus in view");
    verify_controls();

    // With another focus owner, a hovered section label styles its owner and focus stays independent.
    (void)take(send(FocusNext{}, CommandSource::keyboard));
    require(app.focused() == "section-account" && fully_visible("section-account"),
            "Navigation must wrap to the first section and reveal it");
    (void)take(send(PointerMove{{7}, label_point("section-feature")}));
    require(border("section-feature") == hover_border && border("section-account") == focus_border,
            "Ancestor hover and owner-only focus must stay independent");
    // A branch replacement re-targets the stationary pointer and recovers focus by author ID.
    (void)take(app.activate("section-feature"));
    require(selected.read() == "feature" && border("section-feature") == hover_border &&
                border("section-account") == focus_border && resolve_target(app.inspection(), AuthorIdTarget{"toggle"}),
            "A branch replacement must keep hover over the stationary pointer and focus on its control");
    (void)take(app.activate("section-account"));
    verify_controls();

    // Command-disabled Apply and Appearance show their disabled rule and refuse every route.
    take(app.update([&](ui::Change& change) { change.set(allowed, false); }));
    for (const auto id : {"apply", "appearance"})
        require(border(id) == disabled_border && element(id).style.color == disabled_ink &&
                    !take(app.semantic(id)).enabled && !app.activate(id),
                "Disabled control lost its disabled rule or accepted semantic activation");
    (void)take(send(Scroll{{16, 16}, {0, 4096}}));
    const auto apply_point = label_point("apply");
    (void)take(send(PointerMove{{7}, apply_point}));
    require(border("apply") == disabled_border && take(send(PointerDown{{7}, apply_point})).executions.empty() &&
                take(send(PointerUp{{7}, apply_point})).executions.empty() && !app.invoke("settings.apply") &&
                saves.calls.empty(),
            "Disabled Apply took hover, a pointer activation or a direct request");
    verify_controls();
    std::cout << "Settings interaction feedback: runtime hover, press, focus and disabled rules on one tree, "
                 "rejected feedback kept, replacements keep pointer and focus by author ID, Appearance replaces "
                 "the runtime's sheet and theme\n";
}

// Apply through the runtime facade: keyboard, gamepad, pointer and semantic requests share the Apply command,
// which stages the saved result and saves an owned copy of the draft only once its replacement is accepted. A
// stage rejection, a disabled command or Button and a malformed username save nothing.
void run_apply() {
    constexpr Size form_viewport{640, 360};
    RejectingShaper text(true, "(none)");
    ui::Runtime app({.viewport = form_viewport, .text = &text});
    SaveObservation saves;
    std::vector<CommandSource> applied; // Sources of accepted Apply requests, in order.
    const auto username = app.state("username", take(make_text_edit_state(1, "Ada")));
    const auto enabled = app.state("enabled", false);
    const auto saved = app.state("save-result", std::string("Not saved"));
    const auto disabled = app.state("apply-disabled", false);
    const auto allowed = app.state("allowed", true);
    const auto caption = app.computed("summary", [username, enabled] {
        return "User " + username.read().text + (enabled.read() ? "; feature enabled" : "; feature disabled");
    });
    const auto draft = [&] { return SettingsData{username.read().text, enabled.read()}; };
    require(app.command(ui::Command("settings.edit", "Edit username").run([username](ui::Change& change) {
        if (const auto* edited = change.edited()) change.set(username, *edited);
    })) && app.command(ui::Command("settings.toggle", "Toggle feature").run([enabled](ui::Change& change) {
        change.set(enabled, !enabled.read());
    })) && app.command(ui::Command("settings.apply", "Apply settings").enabled(allowed).run([&](ui::Change& change) {
        const auto settings = draft();
        change.set(saved, saved_caption(unsigned(saves.calls.size()) + 1, settings));
        change.on_accept([&saves, &applied, settings, source = change.source()] {
            saves.save(settings);
            applied.push_back(source);
        });
    })),
            "Settings commands rejected");
    take(app.mount(Settings(
        enabled, caption, false,
        ui::TextInput("Username", username, "settings.edit", {.node = {.id = "username", .source = form_source}}),
        {ui::Button("Apply", "settings.apply", {.node = {.id = "apply", .source = form_source}, .disabled = disabled}),
         ui::Text(saved, {.id = "save-result", .source = form_source})})));
    require(app.record(Presented::environment()).empty(), "Recording did not start");
    Presented presented(app);
    const auto check = [&] {
        const auto values = presented.names();
        const auto settings = draft();
        require(values.at("summary") ==
                        "User " + settings.username + (settings.feature ? "; feature enabled" : "; feature disabled") &&
                    values.at("save-result") == saved.read() && values.at("apply") == "Apply" &&
                    values.at("toggle") == (settings.feature ? "checked Enable feature" : "unchecked Enable feature"),
                "Settings draft, saved result and inspection disagree");
        require(values.at("username") == "Username " + settings.username &&
                    field_text(app).second == selection(username.read()),
                "Combined field projection differs");
        if (!saves.calls.empty())
            require(saved.read() == saved_caption(unsigned(saves.calls.size()), saves.calls.back()),
                    "Saved result must describe the owned host copy");
        const auto& source = element(app, "save-result").source;
        require(source && source->property_arguments.at("text") == form_source,
                "Save observation lost its source expression");
        presented.remember();
    };
    check();
    const auto data = [&] { return std::tuple{username.read(), enabled.read(), saves.calls, saved.read(), applied}; };
    const auto stable = [&] { return std::tuple{data(), app.inspection(), app.frame(), app.focused()}; };
    std::chrono::microseconds time{};
    const auto send = [&](decltype(InputEvent::data) data, CommandSource source = CommandSource::keyboard) {
        const InputEvent event{++time, std::move(data)};
        require(validate(event).empty(), "Invalid normalized input");
        auto update = take(app.dispatch(event, source));
        check();
        return update;
    };
    const auto focused = [&](const char* id) {
        if (app.focused() != id)
            throw std::runtime_error(std::string("Expected focus ") + id + ", got " + app.focused().value_or("<none>"));
    };
    (void)send(FocusNext{});
    (void)send(FocusNext{});
    focused("username");
    require(ran(send(kumihimo::TextInput{"本"}), "settings.edit", CommandSource::keyboard) &&
                draft() == SettingsData{"Ada本", false} && saves.calls.empty(),
            "Editing saved prematurely");
    (void)send(FocusPrevious{});
    require(ran(send(Activate{}), "settings.toggle", CommandSource::keyboard), "Toggle failed");
    (void)send(FocusNext{});
    (void)send(FocusNext{});
    focused("apply");
    require(ran(send(Activate{}), "settings.apply", CommandSource::keyboard) &&
                saves.calls == std::vector<SettingsData>{{"Ada本", true}},
            "Keyboard Apply payload differs");
    focused("apply");
    require(ran(send(Activate{}, CommandSource::gamepad), "settings.apply", CommandSource::gamepad),
            "Gamepad Apply failed");
    // A press saves nothing until its release.
    const auto point = inside(app, "apply");
    const auto before_press = data();
    require(send(PointerDown{{1}, point}, CommandSource::pointer).executions.empty() && data() == before_press,
            "Pointer press saved before release");
    require(ran(send(PointerUp{{1}, point}, CommandSource::pointer), "settings.apply", CommandSource::pointer),
            "Apply release must request one command");
    require(ran(app.activate("apply", CommandSource::agent), "settings.apply", CommandSource::agent),
            "Semantic Apply failed");
    check();
    require(saves.calls.size() == 4 &&
                std::all_of(saves.calls.begin(), saves.calls.end(),
                            [](const SettingsData& payload) { return payload == SettingsData{"Ada本", true}; }) &&
                applied == std::vector{CommandSource::keyboard, CommandSource::gamepad, CommandSource::pointer,
                                       CommandSource::agent},
            "Four Apply routes did not save once each from their sources");
    // A later draft does not change what was saved.
    (void)send(FocusPrevious{});
    focused("username");
    require(ran(send(kumihimo::TextInput{"!"}), "settings.edit", CommandSource::keyboard), "Second edit failed");
    (void)send(FocusPrevious{});
    require(ran(send(Activate{}), "settings.toggle", CommandSource::keyboard), "Second toggle failed");
    require(draft() == SettingsData{"Ada本!", false} && saves.calls.back() == SettingsData{"Ada本", true} &&
                saved.read() == "Saved 4: Ada本; feature enabled",
            "Draft mutation changed the owned saved payload/result");
    (void)send(FocusNext{});
    (void)send(FocusNext{});
    focused("apply");
    // A stage that rejects the saved result keeps the save count, the draft and the presentation.
    for (bool measure : {true, false}) {
        const auto before = stable();
        text.layout = measure;
        text.rejected = saved_caption(5, draft());
        const auto rejected = app.activate("apply", CommandSource::agent);
        text.rejected = "(none)";
        require(located(rejected) && stable() == before,
                "Rejected Apply changed settings/save/presentation or lost its source");
    }
    require(ran(app.activate("apply", CommandSource::agent), "settings.apply", CommandSource::agent) &&
                saves.calls.size() == 5 && saves.calls.back() == draft() &&
                saved.read() == "Saved 5: Ada本!; feature disabled",
            "Retry did not save the edited draft once");
    check();
    // A disabled command and an authored disabled Button refuse every route.
    const auto before_disabled = std::tuple{data(), presented.names(), app.frame()};
    for (bool authored : {false, true}) {
        take(app.update([&](ui::Change& change) {
            change.set(disabled, authored);
            change.set(allowed, authored);
        }));
        check();
        const auto node = take(app.semantic("apply"));
        require(!node.enabled && !node.focusable && node.actions.empty() && app.focused() != "apply" &&
                    !app.activate("apply", CommandSource::agent) && (authored || !app.invoke("settings.apply")),
                "Disabled Apply resolved");
        for (int i = 0; i < 4; ++i)
            require(send(FocusNext{}).executions.empty() && app.focused() != "apply", "Disabled Apply acquired focus");
        require(!app.press_target(point) && send(PointerDown{{2}, point}, CommandSource::pointer).executions.empty() &&
                    send(PointerUp{{2}, point}, CommandSource::pointer).executions.empty(),
                "Disabled pointer Apply activated");
    }
    take(app.update([&](ui::Change& change) {
        change.set(disabled, false);
        change.set(allowed, true);
    }));
    check();
    require(std::get<0>(before_disabled) == data(), "Disabled requests changed settings or saves");
    // A malformed username, a caret inside 本 at bytes 3..6, rejects its replacement where the form composes it.
    auto malformed = username.read();
    malformed.caret = 4;
    const auto before_malformed = stable();
    require(located(app.update([&](ui::Change& change) { change.set(username, malformed); })) &&
                stable() == before_malformed,
            "Malformed username replaced the accepted presentation");
    const auto frames = presented.verify(text, {"settings.toggle", "settings.apply", "settings.apply", "settings.apply",
                                                "settings.apply", "settings.toggle", "settings.apply"});
    std::cout << "Settings Apply: " << saves.calls.size()
              << " owned host saves, shared keyboard/gamepad/pointer/semantic command, staged/disabled rejection; "
                 "replay reaches "
              << presented.size() << " accepted frames in " << frames << " deterministic CPU/replay frames\n";
}
} // namespace

int main() {
    try {
        run_scrolling();
        run_scrolling(true);
        run_feedback();
        run_sections();
        run_apply();
        run_username();
        ui::Session view;
        const auto enabled = view.state("enabled", false);
        const auto disabled = view.state("disabled", false);
        const auto caption = view.computed("summary", [enabled] {
            return enabled.read() ? std::string("Feature enabled") : std::string("Feature disabled");
        });
        const auto form = Settings(enabled, caption, disabled);
        SettingsHost host(view, enabled);
        const auto registry = take(
            CommandRegistry::create({{"settings.toggle", "Toggle feature"}}, {{"settings.toggle", "settings.toggle"}}));
        std::uint64_t generation = 0, sequence = 0;
        auto commands = [&](bool allowed = true) {
            return take(CommandSnapshot::publish(registry, ++generation, CommandMode::production,
                                                 {{"settings.toggle", {allowed}}}));
        };
        PlaceholderTextShaper text;
        auto accepted = prepare(view, form, commands(), text);
        verify(accepted, false);
        view.publish();
        ReplayRecording recording;
        recording.context = actions;
        recording.viewport = viewport;
        recording.document = accepted.tree->document();
        recording.styles = accepted.styles;
        recording.environment.scale = 1.25f;
        recording.environment.locale = "en";
        std::vector<UiDrawList> expected_paint{accepted.paint};
        std::vector<std::vector<ReplayBox>> expected_geometry{geometry(accepted)};

        CommandExecutor executor;
        FocusDispatcher focus;
        std::optional<CommandInvocation> retained;
        auto operate = [&](const ActionRequest& action, CommandSource source) {
            const auto current_ui = accepted.semantic();
            auto invocation = take(accepted.commands.resolve_action(current_ui, action, accepted.commands.generation(),
                                                                    {}, source, ++sequence));
            require(take(executor.execute(accepted.commands, invocation, host, &current_ui)).outcome.status ==
                        CommandOutcomeStatus::success,
                    "Host command failed");
            // Keep a fresh unexecuted request to check stale ownership after replacement.
            retained = take(accepted.commands.resolve_action(current_ui, action, accepted.commands.generation(), {},
                                                             source, ++sequence));
            auto candidate = prepare(view, form, commands(), text);
            verify(candidate, host.feature);
            view.publish();
            accepted = std::move(candidate);
            recording.steps.push_back(ReplayReload{accepted.tree->document(), accepted.styles});
            expected_paint.push_back(accepted.paint);
            expected_geometry.push_back(geometry(accepted));
        };
        auto logical = [&](InputEvent event, CommandSource source) {
            auto dispatch = take(focus.dispatch(accepted.hit(), event));
            recording.steps.push_back(event);
            for (const auto& action : dispatch.actions) operate(action, source);
        };
        logical({1us, FocusNext{}}, CommandSource::keyboard);
        logical({2us, Activate{}}, CommandSource::keyboard);
        require(host.feature, "Keyboard command did not change host state");
        require(take(focus.refresh(accepted.hit())).focused == accepted.tree->find("toggle"),
                "Checkbox author identity must restore keyboard/gamepad focus");
        logical({3us, Activate{}}, CommandSource::gamepad);
        require(!host.feature, "Gamepad logical activation did not change host state");

        const auto target = *accepted.tree->find("toggle");
        recording.steps.push_back(ReplaySemanticAction{AuthorIdTarget{"toggle"}});
        operate(take(request_semantic_action(accepted.semantic(), target, "activate")), CommandSource::agent);
        require(host.feature, "Semantic command did not change host state");

        const auto button = *accepted.tree->find("toggle");
        const auto box = accepted.inspection.elements[button.index].geometry->border_box;
        const Point point{box.origin.x + 2, box.origin.y + 2};
        PointerDispatcher pointer;
        const InputEvent down{4us, PointerDown{{1}, point}};
        const InputEvent up{5us, PointerUp{{1}, point}};
        const auto press = take(pointer.dispatch(accepted.hit(), down));
        recording.steps.push_back(down);
        require(press.actions.empty() && host.feature && host.executions == 3,
                "Pointer press must not activate a controlled Checkbox");
        const auto click = take(pointer.dispatch(accepted.hit(), up));
        recording.steps.push_back(up);
        require(click.actions.size() == 1, "Pointer must request exactly one activation");
        operate(click.actions[0], CommandSource::pointer);
        require(!host.feature && host.executions == 4, "Command order or host state differs");

        // Rejection leaves the accepted document, generation and image inputs owned.
        const auto accepted_document = accepted.tree->document();
        const auto accepted_generation = accepted.inspection.generation;
        const auto invalid = view.lower(ui::Text("bad", {.style = {.text = {.size = 0.f}}, .source = form_source}));
        require(!invalid && invalid.diagnostics[0].source && invalid.diagnostics[0].source->location == form_source &&
                    accepted.tree->document() == accepted_document &&
                    accepted.inspection.generation == accepted_generation,
                "Invalid candidate replaced accepted presentation");
        auto reject_disabled = [&](const Snapshot& snapshot) {
            const auto owner = *snapshot.tree->find("toggle");
            const auto ui = snapshot.semantic();
            const auto semantics = take(build_semantic_tree(ui));
            for (const auto& node : semantics.nodes)
                if (node.id == "toggle")
                    require(!node.enabled && !node.focusable && node.actions.empty(),
                            "Disabled Checkbox eligibility differs");
            require(!request_semantic_action(ui, owner, "activate"), "Disabled semantic activation accepted");
            require(!snapshot.commands.resolve_action(ui, {"activate", "settings.toggle", owner},
                                                      snapshot.commands.generation(), {}, CommandSource::agent,
                                                      ++sequence),
                    "Disabled direct command request accepted");
            FocusDispatcher denied_focus;
            require(!take(denied_focus.dispatch(snapshot.hit(), {6us, FocusNext{}})).focused &&
                        take(denied_focus.dispatch(snapshot.hit(), {7us, Activate{}})).actions.empty(),
                    "Disabled Checkbox received logical focus/activation");
            PointerDispatcher denied_pointer;
            require(take(denied_pointer.dispatch(snapshot.hit(), {8us, PointerDown{{2}, point}})).actions.empty() &&
                        take(denied_pointer.dispatch(snapshot.hit(), {9us, PointerUp{{2}, point}})).actions.empty(),
                    "Disabled Checkbox received pointer activation");
            require(!host.feature && host.executions == 4, "Disabled request changed host state");
        };
        const auto command_disabled = prepare(view, form, commands(false), text);
        reject_disabled(command_disabled);
        view.update([&] { disabled.write(true); });
        const auto authored_disabled = prepare(view, form, commands(), text);
        reject_disabled(authored_disabled);
        view.update([&] { disabled.write(false); });
        require(!accepted.commands.resolve_action(accepted.semantic(), {"activate", "settings.toggle", target},
                                                  accepted.commands.generation(), {}, CommandSource::agent, ++sequence),
                "Stale owner accepted");
        const auto current_ui = accepted.semantic();
        require(retained.has_value(), "Missing pending invocation fixture");
        const auto stale = executor.execute(accepted.commands, *retained, host, &current_ui);
        require(!stale && stale.diagnostics.front().code != "consumed_sequence" && !host.feature &&
                    host.executions == 4,
                "Stale retained invocation entered the host");

        recording.steps.push_back(ReplayTick{10us});
        FixtureGlyphs raster;
        GlyphCache cache(raster);
        CpuFrameCapture frames(&cache);
        const auto first = take(run_offscreen({&recording, &text, frames.backend(), &frames}));
        const auto repeated = take(run_offscreen({&recording, &text, frames.backend(), &frames}));
        require(first == repeated && first.output.actions.size() == host.executions,
                "Repeated replay/capture or command action order differs");
        require(first.output.generations.size() == expected_paint.size() + 1,
                "Replay must contain initial, command reloads and final tick generations");
        for (std::size_t i = 0; i < expected_paint.size(); ++i) {
            require(first.output.generations[i].paint == expected_paint[i],
                    "Replay paint differs from accepted full-tree paint");
            require(first.output.generations[i].boxes == expected_geometry[i],
                    "Replay geometry differs from accepted full-tree layout");
        }
        for (const auto& observation : first.output.semantics) {
            bool found = false;
            bool found_check = false;
            const bool enabled_generation = observation.generation == 1 || observation.generation == 3;
            for (const auto& node : observation.nodes)
                if (node.id == "toggle") {
                    found_check = true;
                    require(node.role == SemanticRole::checkbox && node.name == "Enable feature" &&
                                node.selected == enabled_generation,
                            "Replay checked observation differs from accepted host state");
                }
            for (const auto& node : observation.nodes)
                if (node.id == "summary") {
                    found = true;
                    const auto expected = enabled_generation ? "Feature enabled" : "Feature disabled";
                    require(node.name == expected, "Replay semantic summary differs from accepted host state");
                }
            require(found && found_check, "Replay omitted summary or checked semantics");
        }
        const std::vector<std::size_t> action_steps{1, 3, 5, 8};
        for (std::size_t i = 0; i < first.output.actions.size(); ++i)
            require(first.output.actions[i].action == "settings.toggle" && first.output.actions[i].id == "toggle" &&
                        first.output.actions[i].step == action_steps[i],
                    "Replay action target/order differs");
        require(first.frames.front().image != first.frames[1].image &&
                    first.frames.front().image == first.frames[2].image &&
                    first.frames.front().image == first.frames[4].image,
                "CPU pixels do not follow host setting updates");
        std::cout
            << "Settings Checkbox: 4 host commands, coherent checked value/summary, focus, disabled/stale rejection; "
            << first.frames.size() << " deterministic CPU/replay frames (placeholder text, synthetic glyphs)\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
