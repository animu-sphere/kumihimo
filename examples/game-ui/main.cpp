// The game UI reference application: the menus and HUD of a small simulated game, without a window. The game owns its
// screen, clock and settings; the UI presents them on the ordinary runtime and asks for changes by command. A gamepad is the
// only input. The screens are written twice, in game-ui.kumihimo and in C++. Without arguments a script plays the
// whole title, settings and pause scenario in both, checks every step and compares what they present, then checks the
// HUD against the safe area and its pixels.
// --snapshot writes a named screen as a snapshot bundle.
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
#include <span>
#include <sstream>
#include <stdexcept>
#include <tuple>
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

// What the game keeps besides its screens. Only play moves its clock, and only play lets the player jump.
struct World {
    double seconds = 0;
    int jumps = 0;
    double dash_ready = 0, flare_ready = 0; // When each skill can be used again.
    // The cold takes health while the player is outside.
    int health() const { return std::max(10, 100 - 5 * static_cast<int>(seconds)); }
};
constexpr double dash_cooldown = 4, flare_cooldown = 10;
struct Settings {
    int volume = 80;
    bool reduce_motion = false;
    bool operator==(const Settings&) const = default;
};

// The gamepad's buttons, after the host has read the device and applied its dead zones and repeat.
enum class Button { a, b, up, down, left, right, menu };

constexpr Size viewport{1280, 720};
// A margin of 5% of the screen's height on every side, as games keep for screens that crop their edges.
Edges title_safe(Size size) {
    const float margin = size.height * .05f;
    return {margin, margin, margin, margin};
}

// What the player perceives of a presentation, without the runtime's own handles.
struct Shown {
    UiDrawList frame;
    SemanticTree semantics;
    bool operator==(const Shown&) const = default;
};

class Game {
public:
    enum class Source { view, cpp };
    explicit Game(Source source = Source::view)
        : styles_(take(ui::LoadedStyles::parse(read_file(GAME_UI_STYLES), "game-ui.style.kumihimo"))),
          sheet_(screens_sheet()), theme_(take(styles_.theme("Night"))),
          app_({.viewport = viewport, .text = &text_, .sheet = &sheet_, .theme = &theme_, .transitions = true}),
          playing_(app_.state("playing", false)), saved_(app_.state("saved", false)),
          paused_(app_.state("paused", false)), leaving_(app_.state("leaving", false)),
          editing_(app_.state("editing", false)), played_(app_.state("played", std::string())),
          volume_(app_.state("volume", settings_.volume)),
          reduce_motion_(app_.state("reduce_motion", settings_.reduce_motion)),
          applied_(app_.state("applied", settings_)),
          objective_(app_.state("objective", std::string("Reach the north gate"))),
          health_text_(app_.state("health_text", std::string())), health_(app_.state("health", 0)),
          health_lost_(app_.state("health_lost", 0)), skills_(app_.state("skills", std::vector<ui::ViewRecord>{})),
          notices_(app_.state("notices", std::vector<ui::ViewRecord>{})) {
        if (source == Source::view)
            take(app_.mount(take(ui::Runtime::load_view(read_file(GAME_UI_VIEW), "game-ui.kumihimo",
                                                        [](std::string_view file) -> std::optional<std::string> {
                                                            if (file != "game-ui.style.kumihimo") return std::nullopt;
                                                            return read_file(GAME_UI_STYLES);
                                                        }))));
        else
            take(app_.mount([this] { return compose(); }));
        take(app_.update([](ui::Change& c) { c.focus("new-game"); }));
        screen(viewport, title_safe(viewport));
    }

    // The host's window: its size and the part of it the HUD may use, which reaches the UI as a theme token.
    void screen(Size size, Edges safe) {
        auto theme = theme_;
        theme.variables.push_back({"safe_area", ThemeValue(safe)});
        take(app_.resize(size));
        take(app_.update([&](ui::Change& c) { c.theme(std::move(theme)); }));
    }
    void objective(std::string text) {
        take(app_.update([&](ui::Change& c) { c.set(objective_, std::move(text)); }));
    }

    ui::Runtime& app() { return app_; }
    TextShaper& text() { return text_; }
    const World& world() const { return world_; }
    const Settings& settings() const { return settings_; }
    Shown shown() const {
        auto semantics = app_.inspection().semantics;
        for (auto& node : semantics.nodes) {
            node.node.tree = 0;
            if (node.labelled_by) node.labelled_by->tree = 0;
        }
        return {app_.frame(), std::move(semantics)};
    }
    bool running() const { return playing_.read() && !paused_.read(); }

    // One frame: the menus always move, the world only while the game runs.
    void advance(double seconds) {
        ui_time_ += seconds;
        if (running()) {
            world_.seconds += seconds;
            publish();
        }
        take(app_.advance(ui_time_));
    }
    // One press goes to the menu that is open, else to the world.
    void press(Button button) {
        if (running()) {
            if (button == Button::menu) take(app_.invoke(pause_, {}, CommandSource::gamepad));
            if (button == Button::a) ++world_.jumps;
            if (button == Button::b && world_.dash_ready <= world_.seconds)
                world_.dash_ready = world_.seconds + dash_cooldown;
            if (button == Button::up && world_.flare_ready <= world_.seconds)
                world_.flare_ready = world_.seconds + flare_cooldown;
            if (running()) publish();
            return;
        }
        const auto send = [this](auto data) {
            const auto update =
                take(app_.dispatch({std::chrono::microseconds{++events_}, data}, CommandSource::gamepad));
            for (const auto& run : update.executions)
                require(run.outcome.status == CommandOutcomeStatus::success, "A menu command failed");
        };
        switch (button) {
            case Button::a:
                return send(Activate{});
            case Button::b:
            case Button::menu:
                return send(Cancel{});
            case Button::up:
                return send(Navigate{Direction::up});
            case Button::down:
                return send(Navigate{Direction::down});
            case Button::left:
                return send(Navigate{Direction::left});
            case Button::right:
                return send(Navigate{Direction::right});
        }
    }

private:
    static std::string clock(double seconds) {
        const int whole = static_cast<int>(seconds);
        char text[32];
        std::snprintf(text, sizeof text, "Played %d:%02d", whole / 60, whole % 60);
        return text;
    }
    // What the HUD shows of the world, which it never reads itself.
    void show(ui::Change& c, const World& world) {
        c.set(health_, world.health());
        c.set(health_lost_, 100 - world.health());
        c.set(health_text_, "Health " + std::to_string(world.health()));
        const auto skill = [&](std::string id, std::string label, double ready_at, double cooldown) {
            const double left = std::max(0., ready_at - world.seconds), share = 100 * left / cooldown;
            return ui::ViewRecord{
                {"id", std::move(id)},
                {"label", std::move(label)},
                {"status", left > 0 ? std::to_string(static_cast<int>(std::ceil(left))) + " s" : std::string("Ready")},
                {"cooling", share},
                {"ready", 100 - share}};
        };
        c.set(skills_, std::vector{skill("dash", "Dash", world.dash_ready, dash_cooldown),
                                   skill("flare", "Flare", world.flare_ready, flare_cooldown)});
        // Each notice stays for four of the world's seconds.
        std::vector<ui::ViewRecord> notices;
        const std::tuple<double, const char*, const char*> events[] = {{1, "gate", "The north gate is open"},
                                                                       {3, "cold", "Cold drains your health"}};
        for (const auto& [at, id, message] : events)
            if (world.seconds >= at && world.seconds < at + 4)
                notices.push_back({{"id", std::string(id)}, {"message", std::string(message)}});
        c.set(notices_, std::move(notices));
    }
    void publish() {
        take(app_.update([this](ui::Change& c) { show(c, world_); }));
    }
    std::string style(std::string_view name) const { return take(styles_.style_class(name)); }
    // The styles the C++ screens name, and the fade of the dialogs, which a view cannot write.
    StyleSheet screens_sheet() const {
        const FadeTiming fade{.2f, Easing::ease_out};
        auto sheet = take(styles_.sheet());
        sheet.rules.push_back({StyleSelector::of_id("game"), {.child_presence = ChildPresence{fade, fade}}, {}});
        return sheet;
    }
    Settings draft() const { return {volume_.read(), reduce_motion_.read()}; }

    // The screens of game-ui.kumihimo in C++.
    ui::Element compose() const {
        std::vector<ui::Element> screen{playing_.read() ? play() : title()};
        // Each dialog is composed only while it is open, so it fades in and out, and stacks above those before it.
        if (paused_.read()) screen.push_back(pause_menu());
        if (editing_.read()) screen.push_back(settings_screen());
        if (leaving_.read()) screen.push_back(quit_question());
        return ui::Stack(std::move(screen),
                         {.id = "game",
                          .classes = {style("Screen")},
                          .style = {.width = Dimension::percent(100), .height = Dimension::percent(100)}});
    }
    ui::Element title() const {
        return ui::Column({ui::Text("Lantern Road").classes({style("Title")}),
                           ui::Column({ui::Button("Continue", continue_).id("continue"),
                                       ui::Button("New game", start_).id("new-game"),
                                       ui::Button("Settings", edit_).id("title-settings")},
                                      {.style = {.width = Dimension::points(280), .gap = 8.f}})},
                          {.id = "title",
                           .style = {.align = Align::center,
                                     .gap = 32.f,
                                     .stack_horizontal = Align::center,
                                     .stack_vertical = Align::center}});
    }
    ui::Element play() const {
        const auto panel = [this](std::string id, std::vector<ui::Element> children, StyleDeclarations own = {}) {
            return ui::Column(std::move(children),
                              {.id = std::move(id), .classes = {style("HudPanel")}, .style = std::move(own)});
        };
        const auto share = [](double grow, std::vector<std::string> classes = {}) {
            return ui::Box({}, {.classes = std::move(classes), .style = {.grow = static_cast<float>(grow)}});
        };
        const auto number = [](const ui::ViewRecord& record, const char* field) {
            return std::get<double>(record.find(field)->second);
        };
        const auto text = [](const ui::ViewRecord& record, const char* field) {
            return std::get<std::string>(record.find(field)->second);
        };
        const StyleDeclarations side{.width = Dimension::points(240), .shrink = 0.f};
        std::vector<ui::Element> notices, skills;
        for (const auto& notice : notices_.read())
            notices.push_back(panel("notice-" + text(notice, "id"), {ui::Text(text(notice, "message"))}));
        for (const auto& skill : skills_.read())
            skills.push_back(ui::Stack(
                {ui::Column({share(number(skill, "cooling"), {style("Cooling")}), share(number(skill, "ready"))}),
                 ui::Column({ui::Text(text(skill, "label")), ui::Text(text(skill, "status")).classes({style("Muted")})},
                            {.style = {.align = Align::center,
                                       .stack_horizontal = Align::center,
                                       .stack_vertical = Align::center}})},
                {.id = "skill-" + text(skill, "id"),
                 .classes = {style("Slot")},
                 .style = {.width = Dimension::points(80), .height = Dimension::points(80)}}));
        auto gauge = ui::Row({share(health_.read(), {style("Health")}).id("health-left"), share(health_lost_.read())},
                             {.classes = {style("Gauge")}, .style = {.height = Dimension::points(10)}});
        auto side_gap = side;
        side_gap.gap = 8.f;
        return ui::Column(
            {ui::Row({panel("vitals", {ui::Text(health_text_).id("health"), std::move(gauge)}, side),
                      panel("goal", {ui::Text(objective_).id("objective")}, {.min_width = 0.f, .shrink = 1.f}),
                      ui::Column(std::move(notices), {.id = "notices", .style = std::move(side_gap)})},
                     {.style = {.justify = Justify::space_between, .align = Align::start, .gap = 16.f}}),
             ui::Row(std::move(skills), {.id = "skills", .style = {.justify = Justify::end, .gap = 8.f}})},
            {.id = "play",
             .classes = {style("Hud")},
             .style = {.justify = Justify::space_between,
                       .width = Dimension::percent(100),
                       .height = Dimension::percent(100)}});
    }
    ui::Element pause_menu() const {
        return ui::Dialog(
            "Paused",
            {ui::Text(played_).id("played").classes({style("Muted")}), ui::Button("Resume", resume_).id("resume"),
             ui::Button("Settings", edit_).id("pause-settings"), ui::Button("Quit to title", ask_).id("quit")},
            {.node = {.id = "pause", .classes = {style("Menu")}}, .open = true, .close = resume_.id()});
    }
    ui::Element settings_screen() const {
        return ui::Dialog(
            "Settings",
            {ui::Slider("Music volume", ui::bind(volume_), {0, 100, 5}).id("volume"),
             ui::Switch("Reduce motion", ui::bind(reduce_motion_)).id("reduce-motion"),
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
    ui::LoadedStyles styles_;
    StyleSheet sheet_;
    Theme theme_;
    ui::Runtime app_;
    Signal<bool> playing_, saved_, paused_, leaving_, editing_;
    Signal<std::string> played_;
    Signal<int> volume_;
    Signal<bool> reduce_motion_;
    Signal<Settings> applied_;
    Signal<std::string> objective_, health_text_;
    Signal<int> health_, health_lost_;
    Signal<std::vector<ui::ViewRecord>> skills_, notices_;

    // The commands are the only way the menus reach the game, and it registers each once.
    ui::CommandHandle add(ui::Command command, std::function<void(ui::Change&)> run) {
        return take(app_.command(std::move(command.run(std::move(run)))));
    }
    ui::CommandHandle continue_ =
        add(ui::Command("game.continue", "Continue").enabled(saved_), [this](ui::Change& c) { c.set(playing_, true); });
    ui::CommandHandle start_ = add({"game.start", "New game"}, [this](ui::Change& c) {
        c.set(playing_, true);
        show(c, World{});
        c.on_accept([this] { world_ = {}; });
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
    // The settings screen edits a draft: opening it copies the applied settings, and only Apply gives them back.
    ui::CommandHandle edit_ = add({"settings.open", "Settings"}, [this](ui::Change& c) {
        c.set(volume_, settings_.volume);
        c.set(reduce_motion_, settings_.reduce_motion);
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
                c.on_accept([this, next] { settings_ = next; });
            });
};

// Presses buttons and checks after each that focus is on the expected control, which takes input, and that every
// control that takes input is on the screen. An empty name expects no focus: the world has the gamepad.
struct Player {
    Game& game;
    int presses = 0;
    std::vector<Shown> shown; // After every press and every advance.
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
            require(bounds.origin.x >= 0 && bounds.origin.y >= 0 && bounds.origin.x + bounds.size.width <= size.width &&
                        bounds.origin.y + bounds.size.height <= size.height,
                    node.id.value_or("A control") + " leaves the screen" + step);
        }
    }
};

// The whole scenario by gamepad alone, at one screen size.
std::vector<Shown> play_scenario(Size size, Game::Source source) {
    using enum Button;
    Game game(source);
    auto& app = game.app();
    game.screen(size, title_safe(size));
    require(app.record({.animation = ReplayAnimation::clock}).empty(), "The game could not start recording");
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
    player.press(down, "settings-back");
    player.press(right, "settings-apply");
    player.press(a, "settings-back");
    require(game.settings() == Settings{90, true} && app.motion() == Motion::reduced,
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
    require(take(app.semantic("health")).name == "Health 90" && app.presentation().tree.find("notice-gate"),
            "The HUD must follow the world");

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

    const auto played = take(play_replay(take(app.stop_recording()), game.text()));
    for (const auto* frame : {&opening, &halfway, &app.frame()})
        require(std::ranges::any_of(played.generations, [&](const auto& shown) { return shown.paint == *frame; }),
                "Playback must show the same frames");
    require(played.generations.back().paint == app.frame(), "Playback must end at the same frame");
    std::cout << "Game UI: " << player.presses << " gamepad presses through the title, settings and pause at "
              << size.width << "x" << size.height << (source == Game::Source::view ? " in .kumihimo" : " in C++")
              << ", played back to the same frames.\n";
    return std::move(player.shown);
}
// The scenario in both authoring paths, which must show the same after every step.
void compare_sources(Size size) {
    const auto view = play_scenario(size, Game::Source::view);
    const auto cpp = play_scenario(size, Game::Source::cpp);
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

// The HUD on one screen: every part stands inside the safe area and apart from the others, and what the pointer hits
// is what the panels paint, at each device scale.
void check_hud(Size size, Edges safe, const std::string& objective, std::span<const float> scales) {
    const auto at =
        " at " + std::to_string(static_cast<int>(size.width)) + "x" + std::to_string(static_cast<int>(size.height));
    std::vector<Shown> forms;
    for (const auto source : {Game::Source::cpp, Game::Source::view}) {
        Game game(source);
        auto& app = game.app();
        game.screen(size, safe);
        game.objective(objective);
        for (const auto button : {Button::a, Button::b, Button::up}) game.press(button);
        game.advance(3);
        game.advance(1);
        forms.push_back(game.shown());
        if (source != Game::Source::view) continue;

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
            if (id != "game" && id != "play")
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
        const auto hit = app.presentation().hit();
        for (const auto& [point, inside] : probes) {
            const auto target = take(hit_test(hit, point)).target;
            require(target.has_value(), "The game's screen must take every hit");
            bool panel = false; // The target or a parent of it, since a panel's text and gauge have boxes of their own.
            for (auto node = target->index; node != no_inspection_parent; node = elements[node].parent)
                panel = panel || std::ranges::any_of(
                                     panels, [&](const auto& shown) { return shown.first == elements[node].id; });
            require(panel == inside, "A press beside a HUD panel must miss it and one on it must not" + at);
        }
        Glyphs glyphs;
        GlyphCache cache(glyphs);
        CpuFrameCapture frames(&cache);
        for (const float scale : scales) {
            const auto extent = take(capture_extent(size, scale));
            const auto image = take(
                frames.capture({.logical_size = size, .device_scale = scale, .extent = extent, .paint = &app.frame()}));
            const auto pixel = [&](Point point) {
                const auto x = static_cast<std::size_t>(point.x * scale), y = static_cast<std::size_t>(point.y * scale);
                const auto* bytes = image.pixels.data() + (y * extent.width + x) * 4;
                return std::array{bytes[0], bytes[1], bytes[2]};
            };
            const auto canvas = pixel({1, 1});
            for (const auto& [point, inside] : probes)
                require((pixel(point) != canvas) == inside,
                        "The HUD must paint where it is hit" + at + " and scale " + std::to_string(scale));
        }
    }
    require(forms[0] == forms[1], "The view's HUD and the C++ one differ" + at);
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
    std::cout << "Game UI: the HUD stays in the safe area and paints where it is hit at three aspect ratios and "
              << std::size(scales) << " scales.\n";
}

struct Scenario {
    std::string_view name;
    std::string_view summary;
    std::vector<Button> presses; // From the title.
    double seconds = 1;          // Past every fade.
};
const Scenario scenarios[] = {
    {"title", "The title screen, with nothing to continue yet", {}},
    {"settings",
     "The settings opened from the title, with a changed draft",
     {Button::down, Button::a, Button::right, Button::down}},
    {"hud",
     "The HUD three seconds into the game, with both skills cooling down",
     {Button::a, Button::b, Button::up},
     3},
    {"pause", "The pause menu above the game", {Button::a, Button::menu}},
    {"confirm",
     "The question to quit, stacked above the pause menu",
     {Button::a, Button::menu, Button::down, Button::down, Button::a}},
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
    require(game.app().record().empty(), "The game could not start recording");
    const auto recording = take(game.app().stop_recording());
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

int usage() {
    std::cerr << "Usage: kumihimo_game_ui [--snapshot <scenario> <directory>]\n"
                 "Without arguments, plays the title, settings and pause scenario by scripted gamepad presses at\n"
                 "three aspect ratios, from the .kumihimo view and from C++, and checks focus, the world's clock and\n"
                 "the recording, and that both present the same, then checks the HUD's safe area, hits and pixels.\n"
                 "--snapshot writes the scenario's screen as a snapshot bundle in the directory.\n"
                 "Scenarios:\n";
    list_scenarios();
    return 2;
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            for (const auto size : {Size{960, 720}, viewport, Size{1680, 720}}) compare_sources(size);
            check_huds();
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--snapshot") return snapshot(argv[2], argv[3]);
        return usage();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
