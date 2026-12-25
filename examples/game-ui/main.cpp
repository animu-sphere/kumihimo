// The game UI reference application: the menus of a small simulated game, without a window. The game owns its screen,
// clock and settings; the UI presents them on the ordinary runtime and asks for changes by command. A gamepad is the
// only input. The screens are written twice, in game-ui.kumihimo and in C++. Without arguments a script plays the
// whole title, settings and pause scenario in both, checks every step and compares what they present.
// --snapshot writes a named screen as a snapshot bundle.
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/ui/view_source.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/inspection/offscreen_runner.hpp>
#include <kumihimo/snapshot/snapshot_bundle.hpp>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <span>
#include <sstream>
#include <stdexcept>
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
};
struct Settings {
    int volume = 80;
    bool reduce_motion = false;
    bool operator==(const Settings&) const = default;
};

// The gamepad's buttons, after the host has read the device and applied its dead zones and repeat.
enum class Button { a, b, up, down, left, right, menu };

constexpr Size viewport{1280, 720};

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
          applied_(app_.state("applied", settings_)) {
        if (source == Source::view)
            take(app_.mount(take(ui::Runtime::load_view(read_file(GAME_UI_VIEW), "game-ui.kumihimo",
                                                        [](std::string_view file) -> std::optional<std::string> {
                                                            if (file != "game-ui.style.kumihimo") return std::nullopt;
                                                            return read_file(GAME_UI_STYLES);
                                                        }))));
        else
            take(app_.mount([this] { return compose(); }));
        take(app_.update([](ui::Change& c) { c.focus("new-game"); }));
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
        if (running()) world_.seconds += seconds;
        take(app_.advance(ui_time_));
    }
    // One press goes to the menu that is open, else to the world.
    void press(Button button) {
        if (running()) {
            if (button == Button::menu) take(app_.invoke(pause_, {}, CommandSource::gamepad));
            if (button == Button::a) ++world_.jumps;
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
        return ui::Column({ui::Text("Reach the north gate").id("objective")},
                          {.id = "play", .style = {.padding = Edges{24, 32, 24, 32}}});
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

    // The commands are the only way the menus reach the game, and it registers each once.
    ui::CommandHandle add(ui::Command command, std::function<void(ui::Change&)> run) {
        return take(app_.command(std::move(command.run(std::move(run)))));
    }
    ui::CommandHandle continue_ =
        add(ui::Command("game.continue", "Continue").enabled(saved_), [this](ui::Change& c) { c.set(playing_, true); });
    ui::CommandHandle start_ = add({"game.start", "New game"}, [this](ui::Change& c) {
        c.set(playing_, true);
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
    take(app.resize(size));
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

struct Scenario {
    std::string_view name;
    std::string_view summary;
    std::vector<Button> presses; // From the title.
};
const Scenario scenarios[] = {
    {"title", "The title screen, with nothing to continue yet", {}},
    {"settings",
     "The settings opened from the title, with a changed draft",
     {Button::down, Button::a, Button::right, Button::down}},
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
    game.advance(1); // Past every fade.
    require(game.app().record().empty(), "The game could not start recording");
    const auto recording = take(game.app().stop_recording());
#ifdef _WIN32
    // Readable fixed-cell coverage for the placeholder glyphs from installed Windows fonts; images depend on them.
    settings_native::Glyphs glyphs;
    const std::string glyph_identity = "win32-gdi-fixed-cell";
#else
    struct Marks final : GlyphRasterizer {
        std::uint64_t face_revision(FontId) const override { return 1; }
        Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override {
            return {GlyphBitmap{4, 6, 0, 6, std::vector<std::uint8_t>(24, 255)}, {}};
        }
    } glyphs;
    const std::string glyph_identity = "synthetic-fixture";
#endif
    GlyphCache cache(glyphs);
    CpuFrameCapture frames(&cache);
    const auto run = take(run_offscreen({&recording, &game.text(), frames.backend(), &frames}));
    const auto bundle = take(build_snapshot_bundle(
        recording, run, {.producer = "kumihimo_game_ui", .scenario = std::string(name), .glyphs = glyph_identity}));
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
                 "the recording, and that both present the same.\n"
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
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--snapshot") return snapshot(argv[2], argv[3]);
        return usage();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
