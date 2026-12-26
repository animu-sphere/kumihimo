// The game UI reference application: the menus and HUD of a small simulated game, without a window. The game owns its
// screen, clock and settings; the UI presents them on the ordinary runtime and asks for changes by command. A gamepad is
// enough for every screen, and a pointer can drag items in the pack. The screens are written twice, in game-ui.kumihimo and in C++. Without arguments a script plays the
// whole title, settings and pause scenario in both, checks every step and compares what they present, then checks
// that the HUD holds still under a moving pause menu, its safe area and its pixels, and moves items in the pack.
// --snapshot writes a named screen as a snapshot bundle, and --benchmark times the frames of the HUD and the menus.
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/ui/view_source.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/inspection/offscreen_runner.hpp>
#include <kumihimo/snapshot/snapshot_bundle.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include "pack.hpp"
#include "../../tools/benchmark/benchmark.hpp"
#ifdef _WIN32
#include "../settings-starter/native_win32.hpp"
#endif

using namespace kumihimo;
namespace ui = kumihimo::authoring;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics)
            message += error.code + " at " + error.path + ": " + error.message + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
std::string read_file(const char* path) {
    std::ifstream file(path, std::ios::binary);
    require(bool(file), std::string("Cannot read ") + path);
    std::ostringstream source;
    source << file.rdbuf();
    return source.str();
}

// What the game keeps besides its screens. Only play moves its clock, and only play lets the player act.
struct World {
    double seconds = 0;
    int jumps = 0;
    int throws = 0;                         // A press throws a stone, and dragging on from there turns the camera.
    float turn = 0;                         // How far the camera turned, in the points the pointer moved.
    std::optional<Point> aim;               // Where the pressed pointer is.
    double dash_ready = 0, flare_ready = 0; // When each skill can be used again.
    game::Pack pack = game::starting_pack();
    // The cold takes health while the player is outside.
    int health() const { return std::max(10, 100 - 5 * static_cast<int>(seconds)); }
};
constexpr double dash_cooldown = 4, flare_cooldown = 10;
struct Settings {
    int volume = 80;
    bool reduce_motion = false;
    std::string difficulty = "normal";
    bool operator==(const Settings&) const = default;
};

// The gamepad's buttons, after the host has read the device and applied its dead zones and repeat.
enum class Button { a, b, up, down, left, right, menu };

constexpr std::string_view slot_prefix = "slot-"; // A slot's control is named for the slot.
constexpr Size viewport{1280, 720};
// A margin of 5% of the screen's height on every side, as games keep for screens that crop their edges.
Edges title_safe(Size size) {
    const float margin = size.height * .05f;
    return {margin, margin, margin, margin};
}

// How dialogs and notices come and go, as both views write it.
constexpr ChildPresence fades{{.2f, Easing::ease_out}, {.2f, Easing::ease_out}};

// What the player perceives of a presentation, without the runtime's own handles.
struct Shown {
    UiDrawList frame;
    SemanticTree semantics;
    bool operator==(const Shown&) const = default;
};

enum class Source { view, cpp };

// The look both presentations share, and what a view needs of its files.
struct Look {
    ui::LoadedStyles styles = take(ui::LoadedStyles::parse(read_file(GAME_UI_STYLES), "game-ui.style.kumihimo"));
    StyleSheet sheet = take(styles.sheet()); // The styles the C++ screens name.
    Theme theme = take(styles.theme("Night"));

    std::string style(std::string_view name, std::string_view variant = {}) const {
        return take(styles.style_class(name, variant));
    }
    static ui::LoadedView view(const char* path, std::string file) {
        return take(ui::Runtime::load_view(read_file(path), std::move(file),
                                           [](std::string_view name) -> std::optional<std::string> {
                                               if (name != "game-ui.style.kumihimo") return std::nullopt;
                                               return read_file(GAME_UI_STYLES);
                                           }));
    }
};
Shown shown_by(const ui::Runtime& app) {
    auto semantics = app.inspection().semantics;
    for (auto& node : semantics.nodes) {
        node.node.tree = 0;
        if (node.labelled_by) node.labelled_by->tree = 0;
    }
    return {app.frame(), std::move(semantics)};
}

// The HUD, on a runtime of its own whose time is the world's: while the world holds still, so do its values and
// whatever moves on the way to them. No part of it can be operated, but its panels keep presses from the world.
class Hud {
public:
    Hud(Source source, const Look& look, TextShaper& text, FrameProfiler* profiler = nullptr)
        : look_(look), app_({.viewport = viewport,
                             .text = &text,
                             .sheet = &look.sheet,
                             .theme = &look.theme,
                             .transitions = true,
                             .profiler = profiler,
                             .composes_from_state = true}),
          objective_(app_.state("objective", std::string("Reach the north gate"))), health_(app_.state("health", 0.f)),
          skills_(app_.state("skills", std::vector<ui::ViewRecord>{})),
          notices_(app_.state("notices", std::vector<ui::ViewRecord>{})) {
        if (source == Source::view)
            take(app_.mount(Look::view(GAME_UI_HUD, "hud.kumihimo")));
        else
            take(app_.mount([this] { return compose(); }));
    }
    ui::Runtime& app() { return app_; }
    // The window's size and the part of it the HUD may use, which reaches it as a theme token.
    void screen(Size size, Edges safe) {
        auto theme = look_.theme;
        theme.variables.push_back({"safe_area", ThemeValue(safe)});
        take(app_.resize(size));
        take(app_.update([&](ui::Change& c) { c.theme(std::move(theme)); }));
        settle(); // A new window shows the HUD in its new place at once instead of easing it there.
    }
    void settle() {
        if (const auto settled = app_.transitions_settle()) take(app_.advance(*settled));
    }
    void objective(std::string text) {
        take(app_.update([&](ui::Change& c) { c.set(objective_, std::move(text)); }));
    }
    void motion(Motion motion) {
        take(app_.update([&](ui::Change& c) { c.motion(motion); }));
    }
    // The world's time goes back with each new game and a runtime's does not, so the HUD counts its own.
    void advance(double seconds) { take(app_.advance(app_.time() + seconds)); }
    // What the HUD shows of the world, which it never reads itself.
    void show(const World& world) {
        take(app_.update([&](ui::Change& c) { project(c, world); }));
    }

private:
    void project(ui::Change& c, const World& world) {
        c.set(health_, world.health() / 100.f);
        const auto skill = [&](std::string id, std::string label, double ready_at, double cooldown) {
            const double left = std::max(0., ready_at - world.seconds), share = left / cooldown;
            return ui::ViewRecord{
                {"id", std::move(id)},
                {"label", std::move(label)},
                {"status", left > 0 ? std::to_string(static_cast<int>(std::ceil(left))) + " s" : std::string("Ready")},
                {"cooling", share}};
        };
        c.set(skills_, std::vector{skill("dash", "Dash", world.dash_ready, dash_cooldown),
                                   skill("flare", "Flare", world.flare_ready, flare_cooldown)});
        // Each notice stays for four of the world's seconds.
        std::vector<ui::ViewRecord> notices;
        const std::tuple<double, const char*, const char*, const char*> events[] = {
            {1, "gate", "The north gate is open", "info"}, {3, "cold", "Cold drains your health", "warning"}};
        for (const auto& [at, id, message, severity] : events)
            if (world.seconds >= at && world.seconds < at + 4)
                notices.push_back(
                    {{"id", std::string(id)}, {"message", std::string(message)}, {"severity", std::string(severity)}});
        c.set(notices_, std::move(notices));
    }
    std::string style(std::string_view name) const { return look_.style(name); }
    // The HUD of hud.kumihimo in C++.
    ui::Element compose() const {
        const auto panel = [this](std::string id, std::vector<ui::Element> children, StyleDeclarations own = {}) {
            return ui::Column(std::move(children),
                              {.id = std::move(id), .classes = {style("HudPanel")}, .style = std::move(own)});
        };
        // The shade of a cooldown, whose `left` share it covers from the top round.
        const auto cooling = [](double left) {
            const Color shade{0x3b / 255.f, 0x44 / 255.f, 0x68 / 255.f, 1}, clear{0, 0, 0, 0};
            const auto end = static_cast<float>(left);
            return ui::Box({}).fill(
                ConicGradient{{.5f, .5f}, 0, {}, {}, {{0, shade}, {end, shade}, {end, clear}, {1, clear}}});
        };
        const auto text = [](const ui::ViewRecord& record, const char* field) {
            return std::get<std::string>(record.find(field)->second);
        };
        const StyleDeclarations side{.width = Dimension::points(240), .shrink = 0.f};
        std::vector<ui::Element> notices, skills;
        for (const auto& notice : notices_.read())
            notices.push_back(
                ui::Notice(text(notice, "message"),
                           {.node = {.id = "notice-" + text(notice, "id"), .classes = {style("HudNotice")}},
                            .severity = text(notice, "severity") == "warning" ? ui::ToastSeverity::warning
                                                                              : ui::ToastSeverity::info}));
        for (const auto& skill : skills_.read())
            skills.push_back(ui::Stack(
                {cooling(std::get<double>(skill.find("cooling")->second)),
                 ui::Column({ui::Text(text(skill, "label")), ui::Text(text(skill, "status")).classes({style("Muted")})},
                            {.style = {.align = Align::center,
                                       .stack_horizontal = Align::center,
                                       .stack_vertical = Align::center}})},
                {.id = "skill-" + text(skill, "id"),
                 .classes = {style("Slot")},
                 .style = {.width = Dimension::points(80), .height = Dimension::points(80)}}));
        auto health = ui::ProgressBar("Health", std::lround(health_.read() * 100) / 100.,
                                      {.node = {.id = "health", .classes = {style("Health")}}});
        auto side_gap = side;
        side_gap.gap = 8.f;
        side_gap.child_presence = fades;
        auto play = ui::Column(
            {ui::Row({panel("vitals", {std::move(health)}, side),
                      panel("goal", {ui::Text(objective_).id("objective")}, {.min_width = 0.f, .shrink = 1.f}),
                      ui::Column(std::move(notices),
                                 {.id = "notices", .style = std::move(side_gap), .pointer_through = true})},
                     {.style = {.justify = Justify::space_between, .align = Align::start, .gap = 16.f},
                      .pointer_through = true}),
             ui::Row(std::move(skills),
                     {.id = "skills", .style = {.justify = Justify::end, .gap = 8.f}, .pointer_through = true})},
            {.id = "play",
             .classes = {style("Hud")},
             .style = {.justify = Justify::space_between,
                       .width = Dimension::percent(100),
                       .height = Dimension::percent(100)},
             .pointer_through = true});
        return ui::Stack({std::move(play)},
                         {.id = "world",
                          .classes = {style("Screen")},
                          .style = {.width = Dimension::percent(100), .height = Dimension::percent(100)},
                          .pointer_through = true});
    }

    const Look& look_;
    ui::Runtime app_;
    Signal<std::string> objective_;
    Signal<float> health_;
    Signal<std::vector<ui::ViewRecord>> skills_, notices_;
};

// The game with its menus, whose runtime follows the player's time and lies above the HUD's.
class Game {
public:
    explicit Game(Source source = Source::view, FrameProfiler* profiler = nullptr)
        : app_({.viewport = viewport,
                .text = &text_,
                .sheet = &look_.sheet,
                .theme = &look_.theme,
                .transitions = true,
                .profiler = profiler}),
          hud_(source, look_, text_, profiler), playing_(app_.state("playing", false)),
          saved_(app_.state("saved", false)), paused_(app_.state("paused", false)),
          leaving_(app_.state("leaving", false)), editing_(app_.state("editing", false)),
          packing_(app_.state("packing", false)), played_(app_.state("played", std::string())),
          volume_(app_.state("volume", settings_.volume)),
          reduce_motion_(app_.state("reduce_motion", settings_.reduce_motion)),
          difficulty_(app_.state("difficulty", settings_.difficulty)), applied_(app_.state("applied", settings_)),
          pack_(app_.state("pack", world_.pack)), held_(app_.state("held", std::string())),
          refused_(app_.state("refused", std::string())), drag_(app_.state("drag", std::optional<ui::TypedDrag>{})) {
        route_drags();
        if (source == Source::view)
            take(app_.mount(Look::view(GAME_UI_VIEW, "game-ui.kumihimo")));
        else
            take(app_.mount([this] { return compose(); }));
        take(app_.update([](ui::Change& c) { c.focus("new-game"); }));
        screen(viewport, title_safe(viewport));
    }

    // The host's window: its size and the part of it the HUD may use.
    void screen(Size size, Edges safe) {
        take(app_.resize(size));
        hud_.screen(size, safe);
    }

    Hud& hud() { return hud_; }
    ui::Runtime& app() { return app_; }
    TextShaper& text() { return text_; }
    const World& world() const { return world_; }
    const Settings& settings() const { return settings_; }
    // Both presentations, the HUD below the menus.
    std::array<Shown, 2> shown() { return {shown_by(hud_.app()), shown_by(app_)}; }
    UiDrawList frame() {
        auto frame = hud_.app().frame();
        const auto& menus = app_.frame().commands;
        frame.commands.insert(frame.commands.end(), menus.begin(), menus.end());
        return frame;
    }
    bool running() const { return playing_.read() && !paused_.read(); }

    // One frame: the menus always move, the world and its HUD only while the game runs.
    void advance(double seconds) {
        ui_time_ += seconds;
        if (running()) {
            world_.seconds += seconds;
            hud_.advance(seconds);
            hud_.show(world_);
        }
        take(app_.advance(ui_time_));
    }
    // One press reaches the menus, else the HUD, else the world.
    void press(Button button) {
        if (offer(logical(button), CommandSource::gamepad) || !running()) return;
        if (button == Button::menu) take(app_.invoke(pause_, {}, CommandSource::gamepad));
        if (button == Button::a) ++world_.jumps;
        if (button == Button::b && world_.dash_ready <= world_.seconds)
            world_.dash_ready = world_.seconds + dash_cooldown;
        if (button == Button::up && world_.flare_ready <= world_.seconds)
            world_.flare_ready = world_.seconds + flare_cooldown;
        hud_.show(world_);
    }
    // The pointer does too, and the world gets the end of a press that began in it even when a menu opened since.
    void point(decltype(InputEvent::data) data) {
        if (offer(data, CommandSource::pointer)) return;
        if (std::holds_alternative<PointerUp>(data) || std::holds_alternative<PointerCancel>(data)) world_.aim.reset();
        if (!running()) return;
        if (const auto* down = std::get_if<PointerDown>(&data)) {
            ++world_.throws;
            world_.aim = down->position;
        }
        if (const auto* move = std::get_if<PointerMove>(&data); move && world_.aim) {
            world_.turn += move->position.x - world_.aim->x;
            world_.aim = move->position;
        }
    }

private:
    static decltype(InputEvent::data) logical(Button button) {
        switch (button) {
            case Button::a:
                return Activate{};
            case Button::up:
                return Navigate{Direction::up};
            case Button::down:
                return Navigate{Direction::down};
            case Button::left:
                return Navigate{Direction::left};
            case Button::right:
                return Navigate{Direction::right};
            case Button::b:
            case Button::menu:
                break;
        }
        return Cancel{};
    }
    // Offers input to the UI from the top down and says whether a part of it claimed it.
    bool offer(const decltype(InputEvent::data)& data, CommandSource source) {
        const InputEvent event{std::chrono::microseconds{++events_}, data};
        for (auto* ui : {&app_, &hud_.app()}) {
            const auto update = take(ui->dispatch(event, source));
            for (const auto& run : update.executions)
                require(run.outcome.status == CommandOutcomeStatus::success, "A menu command failed");
            if (update.claimed) return true;
        }
        return false;
    }

    static std::string clock(double seconds) {
        const int whole = static_cast<int>(seconds);
        char text[32];
        std::snprintf(text, sizeof text, "Played %d:%02d", whole / 60, whole % 60);
        return text;
    }
    std::string style(std::string_view name) const { return look_.style(name); }
    Settings draft() const { return {volume_.read(), reduce_motion_.read(), difficulty_.read()}; }

    // The screens of game-ui.kumihimo in C++.
    ui::Element compose() const {
        std::vector<ui::Element> screen;
        if (!playing_.read()) screen.push_back(title());
        // Each dialog is composed only while it is open, so it fades in and out, and stacks above those before it.
        if (paused_.read()) screen.push_back(pause_menu());
        if (packing_.read()) screen.push_back(pack_screen());
        if (editing_.read()) screen.push_back(settings_screen());
        if (leaving_.read()) screen.push_back(quit_question());
        return ui::Stack(
            std::move(screen),
            {.id = "game",
             .classes = {style("Screen")},
             .style = {.width = Dimension::percent(100), .height = Dimension::percent(100), .child_presence = fades},
             .pointer_through = true});
    }
    ui::Element title() const {
        auto title = ui::Column({ui::Text("Lantern Road").classes({style("Title")}),
                                 ui::Column({ui::Button("Continue", continue_).id("continue"),
                                             ui::Button("New game", start_).id("new-game"),
                                             ui::Button("Settings", edit_).id("title-settings")},
                                            {.style = {.width = Dimension::points(280), .gap = 8.f}})},
                                {.style = {.align = Align::center,
                                           .gap = 32.f,
                                           .stack_horizontal = Align::center,
                                           .stack_vertical = Align::center}});
        return ui::Stack({std::move(title)},
                         {.id = "title",
                          .classes = {style("Backdrop")},
                          .style = {.width = Dimension::percent(100), .height = Dimension::percent(100)}});
    }
    ui::Element pause_menu() const {
        return ui::Dialog("Paused",
                          {ui::Text(played_).id("played").classes({style("Muted")}),
                           ui::Button("Resume", resume_).id("resume"), ui::Button("Pack", unpack_).id("pause-pack"),
                           ui::Button("Settings", edit_).id("pause-settings"),
                           ui::Button("Quit to title", ask_).id("quit")},
                          {.node = {.id = "pause", .classes = {style("Menu")}}, .open = true, .close = resume_.id()});
    }
    ui::Element slot(const ui::ViewRecord& record) const {
        const auto text = [&](const char* field) { return std::get<std::string>(record.find(field)->second); };
        return ui::Button(text("label"), use_.with({{"slot", text("id")}}), {.accessible_name = text("name")})
            .id("slot-" + text("id"))
            .classes({style("ItemSlot"), look_.style("ItemSlot", text("look"))});
    }
    ui::Element about(const ui::ViewRecord& record) const {
        const auto text = [&](const char* field) { return std::get<std::string>(record.find(field)->second); };
        return ui::Tooltip("slot-" + text("id"),
                           {ui::Text(text("label")), ui::Text(text("about")).classes({style("Muted")})},
                           {.node = {.id = "about-" + text("id"), .classes = {style("ItemTip")}}});
    }
    ui::Element pack_screen() const {
        const auto carried = carried_.read();
        std::vector<ui::VirtualItem> places;
        for (const auto& record : carried)
            places.push_back(
                {std::get<std::string>(record.find("id")->second), std::get<std::string>(record.find("name")->second)});
        const auto place = [&](std::size_t i) {
            std::vector<ui::Element> parts{slot(carried[i])};
            if (std::get<bool>(carried[i].find("filled")->second)) parts.push_back(about(carried[i]));
            return ui::Column(std::move(parts)).padding(4);
        };
        std::vector<ui::Element> worn;
        for (const auto& record : worn_.read()) {
            worn.push_back(ui::Text(std::get<std::string>(record.find("caption")->second)).classes({style("Muted")}));
            worn.push_back(slot(record));
        }
        std::vector<ui::Element> content{
            ui::Row(
                {ui::VirtualGrid(
                     "Carried", std::move(places), place,
                     {.node = {.id = "carried",
                               .style = {.width = Dimension::points(720), .height = Dimension::points(340)}},
                      .layout = app_.virtual_layout("carried"),
                      .columns = 8,
                      .estimate = 64}),
                 ui::Column(std::move(worn), {.id = "worn", .style = {.width = Dimension::points(96), .gap = 6.f}})})
                .gap(20),
            ui::Text(pack_status_).id("pack-status").classes({style("Muted")}),
            ui::Row({ui::Button("Back", stow_).id("pack-back")})};
        if (const auto drag = drag_.read())
            content.push_back(ui::DragPreview(drag->position, {ui::Text(lifted_)},
                                              {.node = {.id = "drag-preview", .classes = {style("ItemDrag")}}}));
        for (const auto& record : worn_.read())
            if (std::get<bool>(record.find("filled")->second)) content.push_back(about(record));
        return ui::Dialog("Pack", std::move(content),
                          {.node = {.id = "pack", .classes = {style("PackMenu")}}, .open = true, .close = stow_.id()});
    }
    ui::Element settings_screen() const {
        return ui::Dialog(
            "Settings",
            {ui::Slider("Music volume", ui::bind(volume_), {0, 100, 5}).id("volume"),
             ui::Switch("Reduce motion", ui::bind(reduce_motion_)).id("reduce-motion"),
             ui::RadioGroup("Difficulty", ui::bind(difficulty_),
                            {{"story", "Story"}, {"normal", "Normal"}, {"hard", "Hard"}})
                 .id("difficulty"),
             ui::Row({ui::Button("Back", close_).id("settings-back"), ui::Button("Apply", apply_).id("settings-apply")})
                 .gap(8)},
            {.node = {.id = "settings", .classes = {style("SettingsMenu")}}, .open = true, .close = close_.id()});
    }
    ui::Element quit_question() const {
        return ui::Dialog(
            "Quit to title?",
            {ui::Text("The game continues from here next time."),
             ui::Row({ui::Button("Keep playing", stay_).id("stay"), ui::Button("Quit", quit_).id("confirm-quit")})
                 .gap(8)},
            {.node = {.id = "quit-question"}, .open = true, .close = stay_.id()});
    }

    World world_;
    Settings settings_;
    double ui_time_ = 0;
    std::int64_t events_ = 0;
    PlaceholderTextShaper text_;
    Look look_;
    ui::Runtime app_;
    Hud hud_;
    Signal<bool> playing_, saved_, paused_, leaving_, editing_, packing_;
    Signal<std::string> played_;
    Signal<int> volume_;
    Signal<bool> reduce_motion_;
    Signal<std::string> difficulty_;
    Signal<Settings> applied_;
    Signal<game::Pack> pack_;
    Signal<std::string> held_, refused_; // The slot being moved, and why a move failed.
    Signal<std::optional<ui::TypedDrag>> drag_;

    // The slot a move starts from, by the gamepad or by a drag.
    std::string moving() const {
        if (drag_.read()) return drag_.read()->source.id.substr(slot_prefix.size());
        return held_.read();
    }
    std::vector<ui::ViewRecord> slots(bool worn) const {
        const auto from = moving();
        const auto pack = pack_.read();
        const auto over = drag_.read() && drag_.read()->target ? drag_.read()->target->target : std::string();
        const auto* source = pack.find(from);
        std::vector<ui::ViewRecord> records;
        for (const auto& slot : pack.slots) {
            if (slot.takes.empty() == worn) continue;
            const bool open = source && game::Pack::allows(*source, slot);
            const std::string look = slot.id == from                                      ? "held"
                                     : open && std::string(slot_prefix) + slot.id == over ? "over"
                                     : open && !slot.takes.empty()                        ? "open"
                                     : slot.item                                          ? "filled"
                                                                                          : "empty";
            auto caption = slot.takes;
            if (!caption.empty()) caption.front() = static_cast<char>(caption.front() - 'a' + 'A');
            // Every slot has a name of its own, which says where an item or a free place is.
            const auto place = worn ? slot.takes + " slot" : "slot " + slot.id.substr(slot.id.find('-') + 1);
            records.push_back({{"id", slot.id},
                               {"label", slot.item ? slot.item->name : std::string("Empty")},
                               {"name", slot.item ? slot.item->name + ", " + place : "Empty " + place},
                               {"caption", std::move(caption)},
                               {"filled", slot.item.has_value()},
                               {"about", slot.item ? slot.item->about : std::string()},
                               {"look", look}});
        }
        return records;
    }
    Computed<std::vector<ui::ViewRecord>> carried_ = app_.computed("carried", [this] { return slots(false); });
    Computed<std::vector<ui::ViewRecord>> worn_ = app_.computed("worn", [this] { return slots(true); });
    Computed<std::string> lifted_ = app_.computed("lifted", [this] {
        const auto from = moving();
        const auto pack = pack_.read();
        const auto* slot = pack.find(from);
        return slot && slot->item ? slot->item->name : std::string();
    });
    Computed<std::string> pack_status_ = app_.computed("pack_status", [this] {
        if (!refused_.read().empty()) return refused_.read();
        const auto name = lifted_.read();
        return name.empty() ? std::string("Choose an item to move it.") : "Moving: " + name;
    });

    // Each item is a payload of its kind and each slot a target for the kinds it takes. The game's own rule then
    // clears a target whose item would not fit where the dragged one came from.
    void route_drags() {
        const auto type = [](const std::string& kind) { return "application/x-game-" + kind; };
        auto errors = app_.drag_drop(
            {.scope = app_.computed("pack_scope",
                                    [this, type] {
                                        DragDropScope scope;
                                        const auto pack = pack_.read();
                                        for (const auto& slot : pack.slots) {
                                            const auto id = std::string(slot_prefix) + slot.id;
                                            if (slot.item)
                                                scope.sources.push_back({id, type(slot.item->kind), {.move = true}});
                                            DropTarget target{id, {}, {.move = true}};
                                            for (const auto& kind : game::item_kinds)
                                                if (slot.takes.empty() || slot.takes == kind)
                                                    target.types.push_back(type(kind));
                                            scope.targets.push_back(std::move(target));
                                        }
                                        return scope;
                                    }),
             .drag = drag_,
             .command = "pack.move",
             .arguments = [](const ui::TypedDrag& drag) {
                 return CommandArguments{{"from", drag.source.id.substr(slot_prefix.size())},
                                         {"to", drag.target->target.substr(slot_prefix.size())}};
             }});
        for (auto& error : app_.validate(drag_, [this](std::optional<ui::TypedDrag>& drag, ui::Change&) {
                 if (!drag) return;
                 const auto barred = [&](const DragOver& over) {
                     return !pack_.read().allows(drag->source.id.substr(slot_prefix.size()),
                                                 over.target.substr(slot_prefix.size()));
                 };
                 if (drag->target && barred(*drag->target)) drag->target.reset();
                 std::erase_if(drag->targets, barred);
             }))
            errors.push_back(std::move(error));
        if (!errors.empty()) (void)take(Result<int>{std::nullopt, std::move(errors)});
    }
    // The one way an item changes its place, for a gamepad, a drag and any program that asks.
    void move(ui::Change& c, const std::string& from, const std::string& to) {
        if (!pack_.read().allows(from, to)) return c.fail("pack_move", "This item does not fit there.");
        auto next = pack_.read().moved(from, to);
        c.set(pack_, next);
        c.set(held_, std::string());
        c.set(refused_, std::string());
        c.on_accept([this, next = std::move(next)] { world_.pack = next; });
    }

    // The commands are the only way the menus reach the game, and it registers each once.
    ui::CommandHandle add(ui::Command command, std::function<void(ui::Change&)> run) {
        return take(app_.command(std::move(command.run(std::move(run)))));
    }
    ui::CommandHandle continue_ =
        add(ui::Command("game.continue", "Continue").enabled(saved_), [this](ui::Change& c) { c.set(playing_, true); });
    ui::CommandHandle start_ = add({"game.start", "New game"}, [this](ui::Change& c) {
        c.set(playing_, true);
        c.on_accept([this] {
            world_ = {};
            hud_.show(world_);
        });
    });
    ui::CommandHandle pause_ = add({"game.pause", "Pause"}, [this](ui::Change& c) {
        c.set(played_, clock(world_.seconds));
        c.set(paused_, true);
    });
    ui::CommandHandle resume_ = add({"game.resume", "Resume"}, [this](ui::Change& c) { c.set(paused_, false); });
    ui::CommandHandle ask_ = add({"game.ask_quit", "Quit to title"}, [this](ui::Change& c) { c.set(leaving_, true); });
    ui::CommandHandle stay_ = add({"game.stay", "Keep playing"}, [this](ui::Change& c) { c.set(leaving_, false); });
    ui::CommandHandle quit_ = add({"game.quit", "Quit"}, [this](ui::Change& c) {
        c.set(leaving_, false);
        c.set(paused_, false);
        c.set(playing_, false);
        c.set(saved_, true);
        c.focus("continue");
    });
    // The pack: A lifts the item in a slot and A on another slot puts it there. Cancel puts a lifted item back
    // before it closes the pack.
    static std::string text(const ui::Change& c, const char* name) {
        return std::get<std::string>(c.arguments().at(name));
    }
    ui::CommandHandle unpack_ = add({"pack.open", "Pack"}, [this](ui::Change& c) {
        c.set(pack_, world_.pack);
        c.set(packing_, true);
    });
    ui::CommandHandle stow_ = add({"pack.close", "Back"}, [this](ui::Change& c) {
        c.set(refused_, std::string());
        if (held_.read().empty()) return c.set(packing_, false);
        c.focus(std::string(slot_prefix) + held_.read());
        c.set(held_, std::string());
    });
    ui::CommandHandle move_ = add(ui::Command("pack.move", "Move an item")
                                      .parameter({.name = "from", .type = CommandParameterType::string})
                                      .parameter({.name = "to", .type = CommandParameterType::string}),
                                  [this](ui::Change& c) { move(c, text(c, "from"), text(c, "to")); });
    ui::CommandHandle use_ = add(
        ui::Command("pack.use", "Lift or put down").parameter({.name = "slot", .type = CommandParameterType::string}),
        [this](ui::Change& c) {
            const auto id = text(c, "slot");
            const auto pack = pack_.read();
            const auto* slot = pack.find(id);
            c.set(refused_, std::string());
            if (held_.read().empty()) {
                if (slot && slot->item) c.set(held_, id);
            } else if (held_.read() == id) {
                c.set(held_, std::string());
            } else if (pack.allows(held_.read(), id)) {
                move(c, held_.read(), id);
            } else {
                c.set(refused_, std::string("That does not fit here."));
            }
        });
    // The settings screen edits a draft: opening it copies the applied settings, and only Apply gives them back.
    ui::CommandHandle edit_ = add({"settings.open", "Settings"}, [this](ui::Change& c) {
        c.set(volume_, settings_.volume);
        c.set(reduce_motion_, settings_.reduce_motion);
        c.set(difficulty_, settings_.difficulty);
        c.set(editing_, true);
    });
    ui::CommandHandle close_ = add({"settings.close", "Back"}, [this](ui::Change& c) { c.set(editing_, false); });
    ui::CommandHandle apply_ =
        add(ui::Command("settings.apply", "Apply")
                .enabled(app_.computed("changed", [this] { return draft() != applied_.read(); })),
            [this](ui::Change& c) {
                const auto next = draft();
                c.set(applied_, next);
                c.motion(next.reduce_motion ? Motion::reduced : Motion::full);
                c.on_accept([this, next] {
                    settings_ = next;
                    hud_.motion(next.reduce_motion ? Motion::reduced : Motion::full);
                });
            });
};

// Presses buttons and checks after each that focus is on the expected control, which takes input, and that every
// control that takes input is on the screen. An empty name expects no focus: the world has the gamepad.
struct Player {
    Game& game;
    int presses = 0;
    std::vector<std::array<Shown, 2>> shown; // After every press and every advance.
    void press(Button button, std::string_view expected) {
        game.press(button);
        ++presses;
        settled(expected);
    }
    void advance(double seconds) {
        game.advance(seconds);
        shown.push_back(game.shown());
    }
    void settled(std::string_view expected) {
        shown.push_back(game.shown());
        const auto step = " after press " + std::to_string(presses);
        const auto focused = game.app().focused().value_or("");
        require(focused == expected, "Focus is on '" + focused + "', not '" + std::string(expected) + "'" + step);
        const auto tree = take(build_semantic_tree(game.app().presentation().semantic()));
        for (const auto& node : tree.nodes) {
            if (node.focused) require(node.enabled && node.focusable, "The focused control takes no input" + step);
            if (!node.enabled || !node.focusable) continue;
            const auto& size = game.app().presentation().layout.boxes.front().border_box.size;
            const auto box = std::ranges::find_if(game.app().presentation().layout.boxes,
                                                  [&](const LayoutBox& b) { return b.node == node.node; });
            require(box != game.app().presentation().layout.boxes.end(), "A control has no box" + step);
            const auto bounds = box->visual_bounds();
            // The pack scrolls to the slots outside its viewport.
            if (!node.focused && node.id && node.id->starts_with("slot-pack-")) continue;
            require(bounds.origin.x >= 0 && bounds.origin.y >= 0 && bounds.origin.x + bounds.size.width <= size.width &&
                        bounds.origin.y + bounds.size.height <= size.height,
                    node.id.value_or("A control") + " leaves the screen" + step);
        }
    }
};

void record(ui::Runtime& app) {
    if (auto errors = app.record({.animation = ReplayAnimation::clock}); !errors.empty())
        (void)take(Result<int>{std::nullopt, std::move(errors)});
}
// Playback of a runtime's recording ends at the frame it shows now and passes through the others.
void played_back(ui::Runtime& app, TextShaper& text, const std::vector<UiDrawList>& frames) {
    const auto played = take(play_replay(take(app.stop_recording()), text));
    for (const auto& frame : frames)
        require(std::ranges::any_of(played.generations, [&](const auto& shown) { return shown.paint == frame; }),
                "Playback must show the same frames");
    require(played.generations.back().paint == app.frame(), "Playback must end at the same frame");
}

// The whole scenario by gamepad alone, at one screen size.
std::vector<std::array<Shown, 2>> play_scenario(Size size, Source source) {
    using enum Button;
    Game game(source);
    auto& app = game.app();
    game.screen(size, title_safe(size));
    auto& hud = game.hud().app();
    for (auto* runtime : {&app, &hud}) record(*runtime);
    Player player{game};
    const auto shown = [&](std::string_view id) { return bool(app.semantic(id)); };

    // Title: nothing to continue yet, so Up from New game finds no control.
    player.settled("new-game");
    player.press(up, "new-game");
    player.press(down, "title-settings");

    // Settings: Back forgets the draft, Apply keeps it and then has nothing left to do.
    player.press(a, "volume");
    player.press(left, "volume");
    player.press(b, "title-settings");
    require(game.settings() == Settings{}, "Leaving the settings must change nothing");
    player.press(a, "volume");
    require(take(app.semantic("volume")).name == "Music volume: 80", "The settings must open with the applied values");
    player.press(right, "volume");
    player.press(right, "volume");
    player.press(down, "reduce-motion");
    player.press(a, "reduce-motion");
    require(game.settings() == Settings{}, "A draft must not apply itself");
    // Directions alone pass through the difficulty both ways and choose nothing; A chooses.
    player.press(down, "difficulty-option-story");
    player.press(up, "reduce-motion");
    player.press(down, "difficulty-option-story");
    player.press(down, "difficulty-option-normal");
    player.press(down, "difficulty-option-hard");
    player.press(down, "settings-back");
    require(take(app.semantic("difficulty-option-normal")).selected == true, "Passing a group must choose nothing");
    player.press(up, "difficulty-option-hard");
    player.press(a, "difficulty-option-hard");
    player.press(down, "settings-back");
    player.press(right, "settings-apply");
    player.press(a, "settings-back");
    require(game.settings() == Settings{90, true, "hard"} && app.motion() == Motion::reduced,
            "Apply must give the game its settings and the runtime its motion preference");
    player.press(a, "title-settings");

    // Play: the gamepad reaches the world, whose clock runs.
    player.press(up, "new-game");
    player.press(a, "");
    player.advance(1);
    player.press(a, "");
    player.advance(1);
    require(game.world().jumps == 1 && game.world().seconds == 2, "The world must run and take the gamepad");
    player.press(b, "");
    player.press(up, "");
    const auto health = take(hud.semantic("health"));
    require(health.role == SemanticRole::progress_bar && health.name == "Health" && health.value == "90%" &&
                take(hud.semantic("notice-gate")).role == SemanticRole::status,
            "The HUD must follow the world, and its meaning say so");

    // Pause: the menu fades in while the world holds still.
    player.press(menu, "resume");
    const auto opening = app.frame();
    player.advance(.05);
    const auto halfway = app.frame();
    player.advance(1);
    require(opening != halfway && halfway != app.frame() && !app.transitioning(), "The pause menu must fade in");
    require(game.world().seconds == 2 && take(app.semantic("played")).name == "Played 0:02",
            "The world must hold still while the menu moves");

    // The settings open above the pause menu, and Back returns to it.
    player.press(down, "pause-pack");
    player.press(down, "pause-settings");
    player.press(a, "volume");
    player.press(b, "pause-settings");

    // Cancel the question, then resume with the same button that opened the menu.
    player.press(down, "quit");
    player.press(a, "stay");
    player.press(b, "quit");
    require(shown("pause") && !shown("quit-question"), "Cancel must close the question alone");
    player.press(menu, "");
    player.advance(1);
    require(game.world().seconds == 3 && game.world().jumps == 1,
            "Resuming must run the world and press nothing in it");

    // Confirm the question: both dialogs close and the title can continue.
    player.press(menu, "resume");
    player.press(down, "pause-pack");
    player.press(down, "pause-settings");
    player.press(down, "quit");
    player.press(a, "stay");
    player.press(right, "confirm-quit");
    player.press(a, "continue");
    player.advance(1);
    require(shown("continue") && !shown("pause") && game.world().seconds == 3, "Quitting must return to the title");
    player.press(a, "");
    player.advance(.5);
    require(game.world().seconds == 3.5 && game.world().jumps == 1, "Continue must resume the same world");

    played_back(app, game.text(), {opening, halfway});
    played_back(hud, game.text(), {});
    std::cout << "Game UI: " << player.presses << " gamepad presses through the title, settings and pause at "
              << size.width << "x" << size.height << (source == Source::view ? " in .kumihimo" : " in C++")
              << ", played back to the same frames.\n";
    return std::move(player.shown);
}
// The scenario in both authoring paths, which must show the same after every step.
void compare_sources(Size size) {
    const auto view = play_scenario(size, Source::view);
    const auto cpp = play_scenario(size, Source::cpp);
    require(view.size() == cpp.size(), "Both authoring paths must take the same steps");
    for (std::size_t i = 0; i < view.size(); ++i)
        require(view[i] == cpp[i], "The view and the C++ screens differ at step " + std::to_string(i));
}

#ifdef _WIN32
// Readable fixed-cell coverage for the placeholder glyphs from installed Windows fonts; images depend on them.
using Glyphs = settings_native::Glyphs;
constexpr std::string_view glyph_identity = "win32-gdi-fixed-cell";
#else
struct Glyphs final : GlyphRasterizer {
    std::uint64_t face_revision(FontId) const override { return 1; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override {
        return {GlyphBitmap{4, 6, 0, 6, std::vector<std::uint8_t>(24, 255)}, {}};
    }
};
constexpr std::string_view glyph_identity = "synthetic-fixture";
#endif

Point middle(ui::Runtime& app, std::string_view id) {
    for (const auto& element : app.inspection().elements)
        if (element.id == id && element.geometry) {
            const auto& box = element.geometry->border_box;
            return {box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
        }
    throw std::runtime_error("The screen shows no " + std::string(id));
}
std::array<int, 3> pixel(const CapturedImage& image, Point point, float scale) {
    const auto x = static_cast<std::size_t>(point.x * scale), y = static_cast<std::size_t>(point.y * scale);
    const auto* bytes = image.pixels.data() + (y * image.extent.width + x) * 4;
    return {bytes[0], bytes[1], bytes[2]};
}

// Pausing in the middle of the HUD's motion stops it there while the menu fades in, and resuming goes on from there.
std::array<Shown, 2> check_clocks(Source source) {
    Game game(source);
    auto& menus = game.app();
    auto& hud = game.hud().app();
    for (auto* runtime : {&menus, &hud}) record(*runtime);
    game.press(Button::a);
    game.advance(1); // The first notice starts to fade in and the health to fall.
    game.advance(.1);
    require(hud.transitioning() && !menus.transitioning(), "The HUD must move while the menus rest");
    const auto held = hud.frame();
    game.press(Button::menu);
    std::vector<UiDrawList> menu_frames;
    for (int frame = 0; frame < 6; ++frame) {
        menu_frames.push_back(menus.frame());
        game.advance(.03);
        require(hud.frame() == held && hud.transitioning(), "The HUD must hold still in the middle of its motion");
        require(menus.frame() != menu_frames.back(), "The pause menu must keep moving");
    }
    game.advance(1);
    require(!menus.transitioning() && hud.frame() == held, "The menu must settle over the still HUD");

    // One frame of both: the menu covers the middle and its scrim darkens the HUD without hiding it.
    Glyphs glyphs;
    GlyphCache cache(glyphs);
    CpuFrameCapture frames(&cache);
    const auto extent = take(capture_extent(viewport, 1));
    const auto below = take(frames.capture({.logical_size = viewport, .extent = extent, .paint = &hud.frame()}));
    const auto both = game.frame();
    const auto screen = take(frames.capture({.logical_size = viewport, .extent = extent, .paint = &both}));
    const auto health = middle(hud, "health-fill"), menu = middle(menus, "pause-panel");
    const auto lit = pixel(below, health, 1), dimmed = pixel(screen, health, 1);
    require(dimmed[0] < lit[0] && dimmed[0] > dimmed[1] && dimmed[0] > dimmed[2],
            "The HUD must show through the pause menu's scrim");
    require(pixel(screen, menu, 1) != pixel(below, menu, 1), "The pause menu must cover the world");

    game.press(Button::menu);
    game.advance(.05);
    require(hud.frame() != held && hud.transitioning(), "The HUD must go on from where it stopped");
    const auto going = hud.frame();
    game.advance(.5);
    require(!hud.transitioning(), "The HUD must settle");
    played_back(menus, game.text(), menu_frames);
    played_back(hud, game.text(), {held, going});
    return game.shown();
}

// The HUD on one screen: every part stands inside the safe area and apart from the others, and what the pointer hits
// is what the panels paint, at each device scale.
void check_hud(Size size, Edges safe, const std::string& objective, std::span<const float> scales) {
    const auto at =
        " at " + std::to_string(static_cast<int>(size.width)) + "x" + std::to_string(static_cast<int>(size.height));
    std::vector<std::array<Shown, 2>> forms;
    for (const auto source : {Source::cpp, Source::view}) {
        Game game(source);
        auto& app = game.hud().app();
        game.screen(size, safe);
        game.hud().objective(objective);
        for (const auto button : {Button::a, Button::b, Button::up}) game.press(button);
        game.advance(3);
        game.advance(1);
        forms.push_back(game.shown());
        if (source != Source::view) continue;

        const auto& elements = app.inspection().elements;
        const Rect room{{safe.left, safe.top},
                        {size.width - safe.left - safe.right, size.height - safe.top - safe.bottom}};
        const auto within = [](const Rect& inner, const Rect& outer) {
            constexpr float slack = .01f;
            return inner.origin.x >= outer.origin.x - slack && inner.origin.y >= outer.origin.y - slack &&
                   inner.origin.x + inner.size.width <= outer.origin.x + outer.size.width + slack &&
                   inner.origin.y + inner.size.height <= outer.origin.y + outer.size.height + slack;
        };
        std::vector<std::pair<std::string, Rect>> panels;
        for (const auto& element : elements) {
            if (!element.geometry) continue;
            const auto& box = element.geometry->border_box;
            const auto id = element.id.value_or("");
            if (id != "world" && id != "play")
                require(within(box, room), "HUD element '" + id + "' leaves the safe area" + at);
            for (const auto* name : {"vitals", "goal", "notice-gate", "notice-cold", "skill-dash", "skill-flare"})
                if (id == name) panels.emplace_back(id, box);
        }
        require(panels.size() == 6, "The HUD must show every part" + at);
        const auto overlap = [](const Rect& a, const Rect& b) {
            return a.origin.x < b.origin.x + b.size.width && b.origin.x < a.origin.x + a.size.width &&
                   a.origin.y < b.origin.y + b.size.height && b.origin.y < a.origin.y + a.size.height;
        };
        for (std::size_t i = 0; i < panels.size(); ++i)
            for (std::size_t j = 0; j < i; ++j)
                require(!overlap(panels[i].second, panels[j].second),
                        panels[i].first + " covers " + panels[j].first + at);

        // A unit inside and outside the middle of each edge, where the screen goes on.
        std::vector<std::pair<Point, bool>> probes;
        for (const auto& [id, box] : panels) {
            const float left = box.origin.x, top = box.origin.y, right = left + box.size.width,
                        bottom = top + box.size.height, x = (left + right) / 2, y = (top + bottom) / 2;
            for (const float out : {-1.f, 1.f})
                for (const auto point :
                     {Point{left - out, y}, Point{right + out, y}, Point{x, top - out}, Point{x, bottom + out}})
                    if (point.x >= 0 && point.y >= 0 && point.x < size.width && point.y < size.height)
                        probes.emplace_back(point, out < 0);
        }
        for (const auto& [point, inside] : probes) {
            const int thrown = game.world().throws;
            game.point(PointerDown{{1}, point});
            game.point(PointerUp{{1}, point});
            require((game.world().throws == thrown) == inside,
                    "A press beside a HUD panel must reach the world and one on it must not" + at);
        }
        Glyphs glyphs;
        GlyphCache cache(glyphs);
        CpuFrameCapture frames(&cache);
        for (const float scale : scales) {
            const auto extent = take(capture_extent(size, scale));
            const auto image = take(
                frames.capture({.logical_size = size, .device_scale = scale, .extent = extent, .paint = &app.frame()}));
            const auto canvas = pixel(image, {1, 1}, scale);
            for (const auto& [point, inside] : probes)
                require((pixel(image, point, scale) != canvas) == inside,
                        "The HUD must paint where it is hit" + at + " and scale " + std::to_string(scale));
        }
    }
    require(forms[0] == forms[1], "The view's HUD and the C++ one differ" + at);
}
// The pointer reaches either the UI or the world, and a press decides for its whole drag.
void check_world_input(Source source) {
    Game game(source);
    auto& hud = game.hud().app();
    for (auto* runtime : {&game.app(), &hud}) record(*runtime);
    const PointerId mouse{1};
    const Point ground{640, 400}, aside{700, 420};
    std::vector<UiDrawList> menu_frames, hud_frames;
    const auto keep = [&] {
        menu_frames.push_back(game.app().frame());
        hud_frames.push_back(hud.frame());
    };
    const auto expect = [&](int throws, float turn, bool aiming, const std::string& message) {
        const auto& world = game.world();
        require(world.throws == throws && world.turn == turn && world.aim.has_value() == aiming, message);
        keep();
    };
    game.point(PointerDown{mouse, middle(game.app(), "new-game")});
    game.point(PointerUp{mouse, middle(game.app(), "new-game")});
    require(game.running(), "A click must start the game");
    expect(0, 0, false, "The click that starts the game must do nothing in it");
    game.advance(2);
    const auto panel = middle(hud, "vitals");

    game.point(PointerDown{mouse, ground});
    game.point(PointerMove{mouse, panel});
    game.point(PointerUp{mouse, panel});
    expect(1, panel.x - ground.x, false, "A drag from the world must stay the world's over a HUD panel");
    game.point(PointerDown{mouse, panel});
    game.point(PointerMove{mouse, ground});
    game.point(PointerUp{mouse, ground});
    expect(1, panel.x - ground.x, false, "A press on a HUD panel must keep its drag from the world");

    // Pausing in the middle of a drag: the world hears of its end, and of nothing that happens in the menu.
    game.point(PointerDown{mouse, ground});
    game.press(Button::menu);
    game.advance(1);
    game.point(PointerMove{mouse, aside});
    expect(2, panel.x - ground.x, true, "The camera must hold still in a pause");
    game.point(PointerUp{mouse, aside});
    expect(2, panel.x - ground.x, false, "The world must hear that its press ended");
    game.point(PointerDown{mouse, {4, 4}});
    game.point(PointerUp{mouse, {4, 4}});
    require(!game.running(), "A press beside the pause menu must not close it");
    game.point(PointerDown{mouse, middle(game.app(), "resume")});
    game.point(PointerUp{mouse, middle(game.app(), "resume")});
    require(game.running(), "A click must resume the game");
    expect(2, panel.x - ground.x, false, "Presses in the pause menu must not reach the world");
    game.advance(1);
    game.point(PointerDown{mouse, ground});
    expect(3, panel.x - ground.x, true, "The world must take the pointer again");
    game.point(PointerCancel{mouse});
    expect(3, panel.x - ground.x, false, "A lost pointer must end the world's press");
    played_back(game.app(), game.text(), menu_frames);
    played_back(hud, game.text(), hud_frames);
}
void check_huds() {
    constexpr float scales[] = {1, 1.5f, 2};
    for (const auto size : {Size{960, 720}, viewport, Size{1680, 720}}) {
        check_hud(size, title_safe(size), "Reach the north gate", scales);
        // A camera notch on one side and a home bar below, with a long and a Japanese objective.
        check_hud(size, {0, 24, 34, 88}, "Light the three signal fires on the ridge, then return before the storm", {});
        check_hud(
            size, {0, 24, 34, 88},
            "\u5317\u306e\u9580\u3078\u5411\u304b\u3044\u3001\u5d50\u306e\u524d\u306b\u706f\u308a\u3092\u3068\u3082\u305b",
            {});
    }
    require(check_clocks(Source::view) == check_clocks(Source::cpp), "The view and the C++ form differ after a pause");
    for (const auto source : {Source::view, Source::cpp}) check_world_input(source);
    std::cout << "Game UI: each press reaches either the UI or the world, also when it is dragged across or the game "
                 "pauses, played back to the same frames.\n"
                 "Game UI: the HUD holds still while the pause menu moves, in .kumihimo and in C++, played back to the "
                 "same frames.\n"
                 "Game UI: the HUD stays in the safe area and paints where it is hit at three aspect ratios and "
              << std::size(scales) << " scales.\n";
}

// The pack by gamepad and then by pointer: items move, exchange and are worn, and a move that the game refuses or the
// player cancels leaves the pack, and the focus, as they were.
std::vector<std::array<Shown, 2>> play_pack(Size size, Source source) {
    using enum Button;
    Game game(source);
    auto& app = game.app();
    game.screen(size, title_safe(size));
    record(app);
    Player player{game};
    const auto pack = [&]() -> const game::Pack& { return game.world().pack; };
    const auto item = [&](std::string_view slot) {
        const auto* at = pack().find(slot);
        return at && at->item ? at->item->id : std::string();
    };
    const auto name = [&](std::string_view id) { return take(app.semantic(id)).name; };
    // The slot whose item a Tooltip describes, if one does.
    const auto described = [&] {
        std::string slot;
        for (const auto& element : app.inspection().elements)
            if (element.id && element.id->starts_with("about-") && element.geometry) {
                require(slot.empty(), "One item is described at a time");
                slot = element.id->substr(6);
            }
        return slot;
    };
    const auto start = pack();
    player.press(a, "");
    player.press(menu, "resume");
    player.press(down, "pause-pack");
    player.press(a, "slot-pack-1");
    std::set<std::string> names;
    for (const auto& element : app.inspection().elements)
        if (element.id && element.id->starts_with("slot-") && element.semantic) names.insert(name(*element.id));
    std::size_t composed = 0;
    for (const auto& element : app.inspection().elements)
        composed += element.id && element.id->starts_with("slot-") && element.semantic;
    require(names.size() == composed && composed < 80 && pack().slots.size() > 2000,
            "Only the slots near what shows must be composed, each with a name of its own");
    require(names.contains("Staff, slot 1") && names.contains("Empty slot 12") && names.contains("Empty weapon slot"),
            "A slot's name must say where it is");
    require(described() == "pack-1", "The pack must describe the item that has focus");

    // Lifted and put back, by Cancel from another slot and by A on its own.
    player.press(a, "slot-pack-1");
    player.press(right, "slot-pack-2");
    require(name("pack-status") == "Moving: Staff" && described() == "pack-2",
            "A lifted item must stay named while focus moves");
    player.press(b, "slot-pack-1");
    require(pack() == start && app.semantic("pack"), "Cancel must put the item back and keep the pack open");
    player.press(a, "slot-pack-1");
    player.press(a, "slot-pack-1");
    require(pack() == start, "Putting an item down where it was must change nothing");

    // To a free slot, then exchanged with another item.
    player.press(a, "slot-pack-1");
    player.press(down, "slot-pack-9");
    player.press(a, "slot-pack-9");
    require(item("pack-1").empty() && item("pack-9") == "staff", "A must put the lifted item into a free slot");
    player.press(a, "slot-pack-9");
    player.press(right, "slot-pack-10");
    player.press(a, "slot-pack-10");
    require(item("pack-9") == "bread" && item("pack-10") == "staff", "A must exchange two items");

    // Worn: every slot is reached by direction, and the bread is refused where the staff fits.
    player.press(left, "slot-pack-9");
    player.press(a, "slot-pack-9");
    for (const auto* id : {"slot-pack-10", "slot-pack-11", "slot-pack-12", "slot-pack-13", "slot-pack-14",
                           "slot-pack-15", "slot-pack-16"})
        player.press(right, id);
    player.press(right, "slot-weapon");
    const auto before = pack();
    player.press(a, "slot-weapon");
    require(pack() == before && name("pack-status") == "That does not fit here.",
            "A refused move must change nothing, keep the item lifted and say why");
    player.press(b, "slot-pack-9");
    player.press(right, "slot-pack-10");
    player.press(a, "slot-pack-10");
    for (const auto* id :
         {"slot-pack-11", "slot-pack-12", "slot-pack-13", "slot-pack-14", "slot-pack-15", "slot-pack-16"})
        player.press(right, id);
    player.press(right, "slot-weapon");
    player.press(a, "slot-weapon");
    require(item("weapon") == "staff" && item("pack-10").empty(), "The staff must be worn");

    // By pointer: a click lifts, as A does, and a drag moves without lifting.
    const PointerId mouse{1};
    const auto point = [&](auto data) {
        game.point(data);
        player.shown.push_back(game.shown());
    };
    const auto grab = [&](std::string_view from, std::string_view over) {
        point(PointerMove{mouse, middle(app, from)});
        point(PointerDown{mouse, middle(app, from)});
        point(PointerMove{mouse, middle(app, over)});
    };
    const auto drag = [&](std::string_view from, std::string_view to) {
        grab(from, to);
        point(PointerUp{mouse, middle(app, to)});
    };
    point(PointerMove{mouse, middle(app, "slot-pack-3")});
    require(described() == "pack-3", "The pack must describe the item under the pointer");
    grab("slot-pack-2", "slot-weapon");
    const auto carried = [&] {
        return std::ranges::any_of(app.inspection().elements, [](const auto& element) {
            return element.id == "drag-preview" && element.geometry;
        });
    };
    require(described().empty() && carried(), "A drag must show the item it carries and hide what describes it");
    point(PointerUp{mouse, middle(app, "slot-weapon")});
    require(item("weapon") == "axe" && item("pack-2") == "staff" && app.focused() == "slot-pack-2",
            "A drag must exchange items through the same rule");
    require(!carried(), "A drop must take the preview away");
    const auto settled = pack();
    drag("slot-pack-9", "slot-weapon");
    require(pack() == settled, "A drop on a slot of another kind must change nothing");
    drag("slot-weapon", "slot-pack-9");
    require(pack() == settled, "A drop that would wear the other item wrongly must change nothing");
    require(!carried(), "A refused drop must take the preview away");
    grab("slot-pack-2", "slot-pack-20");
    point(PointerCancel{mouse});
    require(!carried() && pack() == settled && app.semantic("pack"), "A cancelled drag must change nothing");
    grab("slot-pack-2", "slot-pack-20");
    player.press(b, "slot-pack-2");
    point(PointerUp{mouse, middle(app, "slot-pack-20")});
    require(!carried() && pack() == settled && app.semantic("pack"),
            "Cancel must end the drag and leave the pack open");

    // Far down the pack: the gamepad carries an item to a slot that was not composed when it was lifted, and a wheel
    // brings one under a drag. The window's shape changes nothing here, so one is enough.
    if (size == Size{1280, 720}) {
        const auto top = [&] { return app.scroll("carried")->geometry.offset.y; };
        player.press(a, "slot-pack-2");
        for (int row = 1; row <= 12; ++row) player.press(down, "slot-pack-" + std::to_string(2 + 8 * row));
        require(top() > 300 && name("pack-status") == "Moving: Staff", "The lifted item must stay lifted out of view");
        player.press(a, "slot-pack-98");
        require(item("pack-98") == "staff" && item("pack-2").empty(), "An item must move to a slot far down the pack");
        grab("slot-pack-98", "slot-pack-90");
        point(Scroll{middle(app, "carried"), {0, 1600}});
        require(top() > 1500 && carried() && app.semantic("slot-pack-283"),
                "A wheel must scroll the pack under a drag");
        point(PointerMove{mouse, middle(app, "slot-pack-283")});
        point(PointerUp{mouse, middle(app, "slot-pack-283")});
        require(item("pack-283") == "staff" && !carried(), "A drag must drop where the pack was scrolled to");
        grab("slot-pack-283", "slot-pack-284");
        point(Scroll{middle(app, "carried"), {0, -2400}});
        point(PointerMove{mouse, middle(app, "slot-pack-2")});
        point(PointerUp{mouse, middle(app, "slot-pack-2")});
        require(top() == 0 && pack() == settled, "Moves back must leave the pack as it was");
    }

    // A move that is refused when a program asks for it leaves the same pack, and one that fits runs the same command.
    const auto refused = take(app.invoke("pack.move", {{"from", std::string("pack-9")}, {"to", std::string("light")}}));
    require(refused.executions.front().outcome.status == CommandOutcomeStatus::error && pack() == settled,
            "The command itself must refuse a move the game does not allow");

    player.press(b, "pause-pack");
    player.press(a, "slot-pack-1");
    require(item("weapon") == "axe" && pack() == settled, "The pack must open as the player left it");
    player.press(b, "pause-pack");
    player.advance(1);
    played_back(app, game.text(), {});
    std::cout << "Game UI: the pack by " << player.presses << " gamepad presses and by drags at " << size.width << "x"
              << size.height << (source == Source::view ? " in .kumihimo" : " in C++")
              << ", played back to the same frames.\n";
    return std::move(player.shown);
}
void compare_packs(Size size) {
    const auto view = play_pack(size, Source::view), cpp = play_pack(size, Source::cpp);
    require(view.size() == cpp.size(), "Both packs must take the same steps");
    for (std::size_t i = 0; i < view.size(); ++i)
        require(view[i] == cpp[i], "The view's pack and the C++ one differ at step " + std::to_string(i));
}

struct Scenario {
    std::string_view name;
    std::string_view summary;
    std::vector<Button> presses; // From the title.
    double seconds = 1;          // Past every fade.
    bool hud = false;            // Write the HUD's presentation instead of the menus'.
};
const Scenario scenarios[] = {
    {"title", "The title screen, with nothing to continue yet", {}},
    {"settings",
     "The settings opened from the title, with a changed draft",
     {Button::down, Button::a, Button::right, Button::down}},
    {"hud",
     "The HUD three seconds into the game, with both skills cooling down",
     {Button::a, Button::b, Button::up},
     3,
     true},
    {"pause", "The pause menu, without the HUD below it", {Button::a, Button::menu}},
    {"confirm",
     "The question to quit, stacked above the pause menu",
     {Button::a, Button::menu, Button::down, Button::down, Button::down, Button::a}},
    {"pack",
     "The pack opened from the pause menu, with the axe lifted and focus on a free slot",
     {Button::a, Button::menu, Button::down, Button::a, Button::right, Button::a, Button::right, Button::right}},
};
void list_scenarios() {
    for (const auto& scenario : scenarios) std::cerr << "  " << scenario.name << ": " << scenario.summary << '\n';
}

int snapshot(std::string_view name, const std::string& directory) {
    const auto scenario = std::ranges::find(scenarios, name, &Scenario::name);
    if (scenario == std::end(scenarios)) {
        std::cerr << "Unknown game UI scenario '" << name << "'. Scenarios:\n";
        list_scenarios();
        return 2;
    }
    Game game;
    for (const auto button : scenario->presses) game.press(button);
    game.advance(scenario->seconds);
    game.hud().settle();
    auto& app = scenario->hud ? game.hud().app() : game.app();
    require(app.record().empty(), "The game could not start recording");
    const auto recording = take(app.stop_recording());
    Glyphs glyphs;
    GlyphCache cache(glyphs);
    CpuFrameCapture frames(&cache);
    const auto run = take(run_offscreen({&recording, &game.text(), frames.backend(), &frames}));
    const auto bundle = take(build_snapshot_bundle(
        recording, run,
        {.producer = "kumihimo_game_ui", .scenario = std::string(name), .glyphs = std::string(glyph_identity)}));
    if (const auto written = write_snapshot_bundle(bundle, directory); !written.empty())
        (void)take(Result<int>{std::nullopt, written});
    std::cout << "Game UI snapshot '" << name << "' written to " << directory << ":\n";
    for (const auto& file : bundle.files) std::cout << "  " << file.path << '\n';
    return 0;
}

// What a game waits for in one frame: the world's new values projected into the HUD, both runtimes advanced to the
// frame's time, and their draw lists ready. Drawing them is the renderer's cost.
constexpr double frame_seconds = 1. / 60;
constexpr int hud_frames = 360; // Six seconds, in which both notices come, one goes and both skills cool down.
using benchmark::Counters;
using benchmark::Sample;

Counters counts(Game& game) {
    Counters counters;
    for (const auto& [name, app] : {std::pair{"hud_", &game.hud().app()}, std::pair{"menu_", &game.app()}}) {
        const std::string prefix = name;
        counters.emplace(prefix + "layout_boxes", app->presentation().layout.boxes.size());
        counters.emplace(prefix + "semantic_entries", app->inspection().semantics.nodes.size());
        counters.emplace(prefix + "draw_commands", app->frame().commands.size());
    }
    return counters;
}
// The game just started, with the title gone.
void start(Game& game) {
    game.press(Button::a);
    game.advance(.25);
}
Counters active_hud(Sample& sample, Source source) {
    Game game(source, sample.profiler);
    start(game);
    game.press(Button::b);
    game.press(Button::up);
    auto& hud = game.hud().app();
    for (int frame = 0; frame < hud_frames; ++frame) {
        const auto before = hud.frame();
        sample.time([&] { game.advance(frame_seconds); });
        require(hud.frame() != before, "Every frame of the active HUD must show new values");
    }
    require(take(hud.semantic("health")).value == "70%" && hud.semantic("notice-cold") && !hud.semantic("notice-gate"),
            "The active HUD must follow the world to its seventh second");
    return counts(game);
}
Counters idle_hud(Sample& sample, Source source) {
    Game game(source, sample.profiler);
    start(game);
    game.advance(30); // Health is at its lowest and every notice is gone.
    game.advance(1);
    const auto before = game.shown();
    const auto presented = game.hud().app().presentation().tree.root();
    for (int frame = 0; frame < hud_frames; ++frame) sample.time([&] { game.advance(frame_seconds); });
    require(game.shown() == before && !game.hud().app().transitioning(), "The idle HUD must stay as it is");
    require(game.hud().app().presentation().tree.root() == presented, "The idle HUD must not be presented again");
    return counts(game);
}
// Times the press that opens a screen, then the frames that fade it in over the HUD.
Counters opened(Sample& sample, std::initializer_list<Button> way, std::string_view id) {
    Game game(Source::view, sample.profiler);
    start(game);
    for (const auto button : std::span(way).first(way.size() - 1)) {
        game.press(button);
        game.advance(1);
    }
    require(!game.app().semantic(id), "The screen must not be open yet");
    sample.time([&] { game.press(*(way.end() - 1)); });
    require(bool(game.app().semantic(id)), "The press must open the screen");
    while (game.app().transitioning()) sample.time([&] { game.advance(frame_seconds); });
    return counts(game);
}
Counters scrolled_pack(Sample& sample) {
    Game game(Source::view, sample.profiler);
    start(game);
    for (const auto button : {Button::menu, Button::down, Button::a}) {
        game.press(button);
        game.advance(1);
    }
    auto& app = game.app();
    const auto over = middle(app, "carried");
    for (int frame = 0; frame < 60; ++frame)
        sample.time([&] {
            game.point(Scroll{over, {0, 48}});
            game.advance(frame_seconds);
        });
    require(app.scroll("carried")->geometry.offset.y == 60 * 48, "Every frame must scroll the pack");
    return counts(game);
}
int run_benchmark(std::span<char*> args) {
    const std::array workloads{
        benchmark::Workload{"first-frame", "Construct the game with its styles and views and show the title",
                            [](Sample& sample) {
                                auto game =
                                    sample.time([&] { return std::make_unique<Game>(Source::view, sample.profiler); });
                                require(game->app().focused() == "new-game" && !game->app().frame().commands.empty(),
                                        "The first frame must show the title");
                                return counts(*game);
                            }},
        benchmark::Workload{"hud-idle", "Frames of a HUD whose world changes nothing it shows",
                            [](Sample& sample) { return idle_hud(sample, Source::view); }},
        benchmark::Workload{"hud-idle-cpp", "The same frames of the HUD composed in C++",
                            [](Sample& sample) { return idle_hud(sample, Source::cpp); }},
        benchmark::Workload{"hud-active", "Frames of a HUD whose values change in every one",
                            [](Sample& sample) { return active_hud(sample, Source::view); }},
        benchmark::Workload{"hud-active-cpp", "The same frames of the HUD composed in C++",
                            [](Sample& sample) { return active_hud(sample, Source::cpp); }},
        benchmark::Workload{"pause-open", "The press that opens the pause menu, then the frames of its fade",
                            [](Sample& sample) { return opened(sample, {Button::menu}, "pause"); }},
        benchmark::Workload{
            "pack-open", "The press that opens the pack of 2,000 slots, then the frames of its fade",
            [](Sample& sample) { return opened(sample, {Button::menu, Button::down, Button::a}, "pack"); }},
        benchmark::Workload{"pack-scroll", "Frames that each scroll the open pack by a step of the wheel",
                            scrolled_pack},
    };
    return benchmark::run(args, {"kumihimo_game_ui", "placeholder", workloads});
}

int usage() {
    std::cerr << "Usage: kumihimo_game_ui [--snapshot <scenario> <directory>]\n"
                 "       kumihimo_game_ui "
              << benchmark::usage
              << "Without arguments, plays the title, settings and pause scenario by scripted gamepad presses at\n"
                 "three aspect ratios, from the .kumihimo view and from C++, and checks focus, the world's clock and\n"
                 "the recording, and that both present the same, moves items in the pack, then checks the HUD while\n"
                 "paused and its safe area, hits and pixels.\n"
                 "--snapshot writes the scenario's screen as a snapshot bundle in the directory.\n"
                 "--benchmark times frames of the HUD and the menus and writes a JSON report; --list names them.\n"
                 "Scenarios:\n";
    list_scenarios();
    return 2;
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            for (const auto size : {Size{960, 720}, viewport, Size{1680, 720}}) {
                compare_sources(size);
                compare_packs(size);
            }
            check_huds();
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--snapshot") return snapshot(argv[2], argv[3]);
        if (std::string_view(argv[1]) == "--benchmark")
            return run_benchmark({argv + 2, static_cast<std::size_t>(argc - 2)});
        return usage();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
