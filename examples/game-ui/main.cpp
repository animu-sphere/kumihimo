// The game UI reference application: the menus and HUD of a small simulated game, without a window. The game owns its
// screen, clock and settings; the UI presents them on the ordinary runtime and asks for changes by command. A gamepad is the
// only input. The screens are written twice, in game-ui.kumihimo and in C++. Without arguments a script plays the
// whole title, settings and pause scenario in both, checks every step and compares what they present, then checks
// that the HUD holds still under a moving pause menu, its safe area and its pixels.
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
    std::string difficulty = "normal";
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

    std::string style(std::string_view name) const { return take(styles.style_class(name)); }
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
// whatever moves on the way to them. It takes no input.
class Hud {
public:
    Hud(Source source, const Look& look, TextShaper& text)
        : look_(look),
          app_({.viewport = viewport, .text = &text, .sheet = &look.sheet, .theme = &look.theme, .transitions = true}),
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
                      ui::Column(std::move(notices), {.id = "notices", .style = std::move(side_gap)})},
                     {.style = {.justify = Justify::space_between, .align = Align::start, .gap = 16.f}}),
             ui::Row(std::move(skills), {.id = "skills", .style = {.justify = Justify::end, .gap = 8.f}})},
            {.id = "play",
             .classes = {style("Hud")},
             .style = {.justify = Justify::space_between,
                       .width = Dimension::percent(100),
                       .height = Dimension::percent(100)}});
        return ui::Stack({std::move(play)},
                         {.id = "world",
                          .classes = {style("Screen")},
                          .style = {.width = Dimension::percent(100), .height = Dimension::percent(100)}});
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
    explicit Game(Source source = Source::view)
        : app_({.viewport = viewport,
                .text = &text_,
                .sheet = &look_.sheet,
                .theme = &look_.theme,
                .transitions = true}),
          hud_(source, look_, text_), playing_(app_.state("playing", false)), saved_(app_.state("saved", false)),
          paused_(app_.state("paused", false)), leaving_(app_.state("leaving", false)),
          editing_(app_.state("editing", false)), played_(app_.state("played", std::string())),
          volume_(app_.state("volume", settings_.volume)),
          reduce_motion_(app_.state("reduce_motion", settings_.reduce_motion)),
          difficulty_(app_.state("difficulty", settings_.difficulty)), applied_(app_.state("applied", settings_)) {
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
    // One press goes to the menu that is open, else to the world.
    void press(Button button) {
        if (running()) {
            if (button == Button::menu) take(app_.invoke(pause_, {}, CommandSource::gamepad));
            if (button == Button::a) ++world_.jumps;
            if (button == Button::b && world_.dash_ready <= world_.seconds)
                world_.dash_ready = world_.seconds + dash_cooldown;
            if (button == Button::up && world_.flare_ready <= world_.seconds)
                world_.flare_ready = world_.seconds + flare_cooldown;
            hud_.show(world_);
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
    std::string style(std::string_view name) const { return look_.style(name); }
    Settings draft() const { return {volume_.read(), reduce_motion_.read(), difficulty_.read()}; }

    // The screens of game-ui.kumihimo in C++.
    ui::Element compose() const {
        std::vector<ui::Element> screen;
        if (!playing_.read()) screen.push_back(title());
        // Each dialog is composed only while it is open, so it fades in and out, and stacks above those before it.
        if (paused_.read()) screen.push_back(pause_menu());
        if (editing_.read()) screen.push_back(settings_screen());
        if (leaving_.read()) screen.push_back(quit_question());
        return ui::Stack(
            std::move(screen),
            {.id = "game",
             .classes = {style("Screen")},
             .style = {.width = Dimension::percent(100), .height = Dimension::percent(100), .child_presence = fades}});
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
    Signal<bool> playing_, saved_, paused_, leaving_, editing_;
    Signal<std::string> played_;
    Signal<int> volume_;
    Signal<bool> reduce_motion_;
    Signal<std::string> difficulty_;
    Signal<Settings> applied_;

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
            const auto canvas = pixel(image, {1, 1}, scale);
            for (const auto& [point, inside] : probes)
                require((pixel(image, point, scale) != canvas) == inside,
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
    require(check_clocks(Source::view) == check_clocks(Source::cpp), "The view and the C++ form differ after a pause");
    std::cout << "Game UI: the HUD holds still while the pause menu moves, in .kumihimo and in C++, played back to the "
                 "same frames.\n"
                 "Game UI: the HUD stays in the safe area and paints where it is hit at three aspect ratios and "
              << std::size(scales) << " scales.\n";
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

int usage() {
    std::cerr << "Usage: kumihimo_game_ui [--snapshot <scenario> <directory>]\n"
                 "Without arguments, plays the title, settings and pause scenario by scripted gamepad presses at\n"
                 "three aspect ratios, from the .kumihimo view and from C++, and checks focus, the world's clock and\n"
                 "the recording, and that both present the same, then checks the HUD while\n"
                 "paused and its safe area, hits and pixels.\n"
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
