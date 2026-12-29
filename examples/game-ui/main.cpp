// The game UI reference application: the menus and HUD of a small simulated game, without a window. The game owns its
// screen, clock and settings; the UI presents them on the ordinary runtime and asks for changes by command. A gamepad is
// enough for every screen, and a pointer can drag items in the pack. The screens are written twice, in game-ui.kumihimo and in C++. Without arguments a script plays the
// whole title, settings and pause scenario in both, checks every step and compares what they present, then checks
// that the HUD holds still under a moving pause menu, its safe area and its pixels, and moves items in the pack.
// --snapshot writes a named screen as a snapshot bundle, and --benchmark times the frames of the HUD and the menus.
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
#include "game/game.hpp"
#include "../../tools/benchmark/benchmark.hpp"
#ifdef _WIN32
#include "../settings-starter/native_win32.hpp"
#endif

namespace {
using namespace game_ui;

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
// The ring around each skill lights up from where its cooldown ends, and is whole once the skill is ready.
void check_rings(Source source) {
    Game game(source);
    game.press(Button::a);
    game.press(Button::b);
    game.press(Button::up);
    Glyphs glyphs;
    GlyphCache cache(glyphs);
    CpuFrameCapture frames(&cache);
    auto& hud = game.hud().app();
    double shown = 0;
    for (const double until : {1., 3., 4., 10.}) {
        game.advance(until - shown);
        shown = until;
        for (const float scale : {1.f, 1.5f}) {
            const auto extent = take(capture_extent(viewport, scale));
            const auto image = take(frames.capture(
                {.logical_size = viewport, .device_scale = scale, .extent = extent, .paint = &hud.frame()}));
            for (const auto& [id, cooldown] :
                 {std::pair{"skill-dash", dash_cooldown}, std::pair{"skill-flare", flare_cooldown}}) {
                const double left = std::max(0., 1 - until / cooldown), tau = 6.283185307179586;
                const auto center = middle(hud, id);
                constexpr int points = 90;
                for (int i = 0; i <= points; ++i) {
                    // The top round itself too, which a whole ring crosses without a seam.
                    const double turn = double(i) / points, radius = 38.5;
                    if (left > 0 && (std::abs(turn - left) < .01 || turn < .01 || turn > .99)) continue;
                    const Point at{center.x + float(radius * std::sin(turn * tau)),
                                   center.y - float(radius * std::cos(turn * tau))};
                    require(pixel(image, at, scale) ==
                                (turn < left ? std::array{0x3b, 0x44, 0x68} : std::array{0xf2, 0xb8, 0x4b}),
                            std::string(id) + "'s ring is wrong " + std::to_string(turn) + " turns round, " +
                                std::to_string(until) + " seconds in");
                }
            }
        }
    }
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
// The readout shakes only while the player's condition fails: the HUD asks for its effect then and for no layer before.
std::vector<Shown> check_readout(Source source) {
    Game game(source);
    auto& hud = game.hud().app();
    record(hud);
    std::vector<UiDrawList> frames;
    std::vector<Shown> forms;
    const auto effects = [&] {
        std::vector<LayerEffect> found;
        for (const auto& command : hud.frame().commands)
            if (const auto* layer = std::get_if<PushLayer>(&command); layer && layer->effect)
                found.push_back(layer->effect->request);
        frames.push_back(hud.frame());
        forms.push_back(shown_by(hud));
        return found;
    };
    game.press(Button::a);
    for (int i = 0; i < 13; ++i) game.advance(1);
    require(!game.world().failing() && effects().empty(), "A steady readout must need no layer");
    for (int i = 0; i < 2; ++i) game.advance(1);
    const auto before = effects();
    game.advance(.5);
    const auto after = effects();
    require(game.world().failing() && before.size() == 1 && after.size() == 1 &&
                before[0].shader == interference_shader && after[0].time > before[0].time,
            "A failing readout must shake with the world's time");
    game.press(Button::menu);
    game.advance(1);
    require(effects() == after, "A paused world must hold the readout still");
    game.press(Button::menu);
    for (int i = 0; i < 4; ++i) game.advance(1);
    require(!game.world().failing() && effects().empty(), "The readout must rest when the cold takes no more");
    played_back(hud, game.text(), frames);
    return forms;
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
    require(check_readout(Source::view) == check_readout(Source::cpp), "The view's failing readout differs from C++'s");
    for (const auto source : {Source::view, Source::cpp}) {
        check_world_input(source);
        check_rings(source);
    }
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
