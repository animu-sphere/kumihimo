#pragma once

// The simulated game: its world, its settings, its HUD and its menus, each written as a view and in C++. It opens no
// window and draws nothing. main.cpp plays and checks it by script, and window/main.cpp presents it in a window.
#include <kumihimo/style/shader_parameters.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/ui/view_source.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include "pack.hpp"

namespace game_ui {
using namespace kumihimo;
namespace ui = kumihimo::authoring;

template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics)
            message += error.code + " at " + error.path + ": " + error.message + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}
inline void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
inline std::string read_file(const char* path) {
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
    int health() const { return std::max(lowest_health, 100 - 5 * static_cast<int>(seconds)); }
    // The cold is taking the last of it. What it leaves at the end is steady again.
    bool failing() const { return health() <= 30 && health() > lowest_health; }
    static constexpr int lowest_health = 10;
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
inline Edges title_safe(Size size) {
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

// The shader that shades a skill's cooldown and the one that shakes a failing readout, by the names the HUD's requests
// give them, and the files the view imports.
constexpr std::string_view cooldown_shader = "game_ui.cooldown", cooldown_file = "shaders/cooldown.slang";
constexpr std::string_view interference_shader = "game_ui.interference",
                           interference_file = "shaders/interference.slang";
// Their parameters, for a host that draws the declared fallbacks instead and so builds no shader. A host that builds
// them passes the declarations the build reflected.
inline ShaderCatalog declared_shaders() {
    using enum ProceduralValueKind;
    return {.fills = {{std::string(cooldown_shader),
                       {.profile = ShaderProfile::fill_v1,
                        .parameters = {{"left", number}, {"shade", color}, {"hand", color}}}}},
            .effects = {{std::string(interference_shader),
                         {.profile = ShaderProfile::effect_v1, .parameters = {{"amount", number}, {"band", number}}}}}};
}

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
inline Shown shown_by(const ui::Runtime& app) {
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
    Hud(Source source, const Look& look, TextShaper& text, FrameProfiler* profiler, ShaderCatalog shaders)
        : look_(look), shaders_(std::move(shaders)), declared_(shaders_), app_({.viewport = viewport,
                                                                                .text = &text,
                                                                                .sheet = &look.sheet,
                                                                                .theme = &look.theme,
                                                                                .shaders = &shaders_,
                                                                                .transitions = true,
                                                                                .profiler = profiler,
                                                                                .composes_from_state = true}),
          objective_(app_.state("objective", std::string("Reach the north gate"))), health_(app_.state("health", 0.f)),
          condition_(app_.state("condition", std::string("steady"))),
          skills_(app_.state("skills", std::vector<ui::ViewRecord>{})),
          notices_(app_.state("notices", std::vector<ui::ViewRecord>{})) {
        // Each composition asks again, so a replaced shader's declaration checks the view that uses it.
        app_.view_shaders(
            [this](std::string_view file) -> std::optional<ui::ViewShader> { return imported(declared_, file); });
        if (source == Source::view)
            take(app_.mount(view_.emplace(Look::view(GAME_UI_HUD, "hud.kumihimo"))));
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
    // Takes the declarations of shaders the host replaced, or returns why the HUD keeps those it has.
    std::vector<Diagnostic> use(ShaderCatalog declared) {
        // What the HUD shows now may use no shader, as before a game starts, so the whole view must take them.
        if (view_) {
            auto errors = ui::check_view(*view_, [&](std::string_view file) { return imported(declared, file); });
            std::erase_if(errors, [](const Diagnostic& d) { return d.severity != Severity::error; });
            if (!errors.empty()) return errors;
        }
        auto previous = std::exchange(declared_, std::move(declared));
        auto replaced = app_.update([&](ui::Change& c) { c.shaders(declared_); });
        if (replaced) return {};
        declared_ = std::move(previous);
        return std::move(replaced.diagnostics);
    }
    const ShaderCatalog& declared() const { return declared_; }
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
    static std::optional<ui::ViewShader> imported(const ShaderCatalog& declared, std::string_view file) {
        const auto of = [](const auto& kind, std::string_view shader) -> std::optional<ui::ViewShader> {
            const auto found = kind.find(shader);
            if (found == kind.end()) return std::nullopt;
            return ui::ViewShader{found->first, found->second};
        };
        if (file == cooldown_file) return of(declared.fills, cooldown_shader);
        if (file == interference_file) return of(declared.effects, interference_shader);
        return std::nullopt;
    }
    void project(ui::Change& c, const World& world) {
        c.set(health_, world.health() / 100.f);
        c.set(condition_, std::string(world.failing() ? "failing" : "steady"));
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
        constexpr Color shade{0x3b / 255.f, 0x44 / 255.f, 0x68 / 255.f, 1},
            hand{0xf2 / 255.f, 0xb8 / 255.f, 0x4b / 255.f, 1}, clear{0, 0, 0, 0};
        // One color for the `left` share of a turn from the top round, and another for the rest.
        const auto turn = [](double left, Color covered, Color open) {
            const auto end = static_cast<float>(left);
            return ConicGradient{{.5f, .5f}, 0, {}, {}, {{0, covered}, {end, covered}, {end, open}, {1, open}}};
        };
        // The shade of a cooldown.
        const auto cooling = [&](double left) {
            return ui::Box({}).fill(ui::Shader(std::string(cooldown_shader))
                                        .param("left", left)
                                        .param("shade", shade)
                                        .param("hand", hand)
                                        .fallback(turn(left, shade, clear)));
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
                 .style = {.width = Dimension::points(80),
                           .height = Dimension::points(80),
                           .border_gradient = turn(std::get<double>(skill.find("cooling")->second), shade, hand)}}));
        auto health = ui::ProgressBar("Health", std::lround(health_.read() * 100) / 100.,
                                      {.node = {.id = "health", .classes = {style("Health")}}});
        auto side_gap = side;
        side_gap.gap = 8.f;
        side_gap.child_presence = fades;
        // The readout shakes while the player's condition fails.
        auto vitals = side;
        if (condition_.read() == "failing")
            vitals.effect = LayerEffect{.shader = std::string(interference_shader),
                                        .time_rate = 1,
                                        .reach = 3,
                                        .named_parameters = NamedShaderParameters{{"amount", 3.f}, {"band", 5.f}}};
        auto readout = ui::Column({ui::Column({std::move(health)}, {.classes = {style("HudPanel")}})},
                                  {.id = "vitals", .style = std::move(vitals)});
        auto play = ui::Column(
            {ui::Row({std::move(readout),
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
    ShaderCatalog shaders_;              // The first declarations, which the runtime borrows.
    ShaderCatalog declared_;             // Those the runtime last accepted.
    std::optional<ui::LoadedView> view_; // Of the HUD written as one.
    ui::Runtime app_;
    Signal<std::string> objective_;
    Signal<float> health_;
    Signal<std::string> condition_;
    Signal<std::vector<ui::ViewRecord>> skills_, notices_;
};

// The game with its menus, whose runtime follows the player's time and lies above the HUD's.
class Game {
public:
    // `shaders` declares what the host's renderer draws.
    explicit Game(Source source = Source::view, FrameProfiler* profiler = nullptr,
                  ShaderCatalog shaders = declared_shaders())
        : app_({.viewport = viewport,
                .text = &text_,
                .sheet = &look_.sheet,
                .theme = &look_.theme,
                .transitions = true,
                .profiler = profiler}),
          hud_(source, look_, text_, profiler, std::move(shaders)), playing_(app_.state("playing", false)),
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
} // namespace game_ui
