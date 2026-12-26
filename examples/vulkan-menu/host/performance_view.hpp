#pragma once

// The menu's performance view: the PerformancePanel over the menu's profiler, in a runtime of its own beside the
// menu. The host composes, submits and presents it outside the frames that profiler records, so the figures are the
// menu's own cost.
#include <kumihimo/default_fonts/font_roles.hpp>
#include <kumihimo/fonts_builtin/builtin_font_shaper.hpp>
#include <kumihimo/inspection/profiling.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/text/glyph_cache.hpp>
#include <kumihimo/ui/performance_panel.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <algorithm>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

class PerformanceView {
public:
    static constexpr float width = 500; // Logical units at the window's right edge.
    static constexpr std::size_t frames = 120;
    static constexpr double refresh_interval = .1; // Seconds between snapshots while the display is live.

    explicit PerformanceView(kumihimo::FrameProfiler& profiler) : profiler_(profiler), glyphs_(text_) {
        kumihimo::set_font_roles(theme_, accepted(kumihimo::default_fonts::register_default_fonts(text_)));
        runtime_.emplace(kumihimo::authoring::RuntimeOptions{
            .viewport = {width, 1}, .text = &text_, .theme = &theme_, .composes_from_state = true});
        shown_ = runtime_->state("shown", Shown{.capturing = profiler_.enabled()});
        left_ = runtime_->state("left", 0.f);
        for (auto& action : kumihimo::authoring::performance_panel_actions(command)) {
            const auto name = action.substr(command.size() + 1);
            (void)accepted(runtime_->command(
                kumihimo::authoring::Command(action, name).run([this, name](kumihimo::authoring::Change& change) {
                    perform(name, change);
                })));
        }
        (void)accepted(runtime_->mount([this] { return compose(); }));
    }
    PerformanceView(const PerformanceView&) = delete;
    PerformanceView& operator=(const PerformanceView&) = delete;

    // The view covers the window right of `left`; its runtime spans the window, so positions need no conversion.
    void place(kumihimo::Size window, float left) {
        (void)accepted(runtime_->update([&](kumihimo::authoring::Change& change) { change.set(left_, left); }));
        (void)accepted(runtime_->resize(window));
        placed_ = changed = true;
    }
    float left() const { return left_.read(); }
    bool placed() const { return placed_; }
    // Shows the profiler's newest frames once the live display is refresh_interval old at `now`, in seconds.
    void refresh(double now) {
        if (paused() || (refreshed_ && now - *refreshed_ < refresh_interval)) return;
        refreshed_ = now;
        auto next = shown_.read();
        next.snapshot = profiler_.snapshot(frames);
        next.capturing = profiler_.enabled();
        took(runtime_->update([&](kumihimo::authoring::Change& change) { change.set(shown_, std::move(next)); }));
    }
    // Routes input; false when the runtime rejected it.
    bool dispatch(const kumihimo::InputEvent& event, kumihimo::CommandSource source) {
        const auto update = runtime_->dispatch(event, source);
        if (update) changed = changed || update.value->replaced;
        return bool(update);
    }
    kumihimo::ProfilingSnapshot snapshot() const { return shown_.read().snapshot; }
    bool capturing() const {
        return shown_.read([](const Shown& shown) { return shown.capturing; });
    }
    bool paused() const {
        return shown_.read([](const Shown& shown) { return shown.paused; });
    }
    kumihimo::GlyphCache& glyphs() { return glyphs_; }
    const kumihimo::authoring::Runtime& runtime() const { return *runtime_; }

    bool changed = true; // The view's paint differs from the last presented frame.

private:
    static constexpr std::string_view command = "performance";
    struct Shown {
        kumihimo::ProfilingSnapshot snapshot;
        bool capturing = false, paused = false;
        std::optional<std::uint64_t> selected;
        bool operator==(const Shown&) const = default;
    };
    template<class T> static T accepted(kumihimo::Result<T> result) {
        if (!result)
            throw std::runtime_error("Performance view: " + result.diagnostics.front().code + " at '" +
                                     result.diagnostics.front().path + "': " + result.diagnostics.front().message);
        return std::move(*result.value);
    }
    void took(kumihimo::Result<kumihimo::authoring::RuntimeUpdate> update) {
        changed = accepted(std::move(update)).replaced || changed;
    }
    void perform(std::string_view name, kumihimo::authoring::Change& change) {
        auto next = shown_.read();
        if (name == "capture") {
            next.capturing = !next.capturing;
            change.on_accept([this, on = next.capturing] { profiler_.enable(on); });
        } else if (name == "pause") {
            next.paused = !next.paused;
            if (!next.paused) next.snapshot = profiler_.snapshot(frames);
        } else if (name == "clear") {
            next.snapshot = {};
            next.selected.reset();
            change.on_accept([this] { profiler_.clear(); });
        } else if (name == "latest")
            next.selected = kumihimo::authoring::step_frame_selection(next.snapshot, std::nullopt, 0);
        else
            next.selected =
                kumihimo::authoring::step_frame_selection(next.snapshot, next.selected, name == "older" ? -1 : 1);
        change.set(shown_, std::move(next));
    }
    kumihimo::authoring::Element compose() const {
        namespace ui = kumihimo::authoring;
        const auto shown = shown_.read();
        const kumihimo::Color surface{.09f, .1f, .13f, 1}, ink{.9f, .92f, .95f, 1};
        return ui::Row(
            {ui::Column({}, {.id = "performance-menu",
                             .style = {.width = kumihimo::Dimension::points(left_.read()), .shrink = 0.f}}),
             ui::ScrollView({accepted(ui::PerformancePanel(shown.snapshot, {.node = {.id = "performance"},
                                                                            .command = std::string(command),
                                                                            .capacity = frames,
                                                                            .rows = 6,
                                                                            .width = 400,
                                                                            .capturing = shown.capturing,
                                                                            .paused = shown.paused,
                                                                            .selected = shown.selected}))},
                            {.id = "performance-view",
                             .style = {.min_width = 0.f,
                                       .min_height = 0.f,
                                       .padding = kumihimo::Edges{12, 12, 12, 12},
                                       .grow = 1.f,
                                       .shrink = 1.f,
                                       .background = surface}})
                 .color(ink)},
            {.id = "performance-window",
             .style = {.width = kumihimo::Dimension::percent(100), .height = kumihimo::Dimension::percent(100)}});
    }

    kumihimo::FrameProfiler& profiler_;
    kumihimo::BuiltinFontShaper text_;
    kumihimo::GlyphCache glyphs_; // Borrows text_.
    kumihimo::Theme theme_ = kumihimo::dark_theme();
    std::optional<kumihimo::authoring::Runtime> runtime_; // Borrows text_ and theme_.
    kumihimo::Signal<Shown> shown_;
    kumihimo::Signal<float> left_;
    std::optional<double> refreshed_;
    bool placed_ = false;
};
