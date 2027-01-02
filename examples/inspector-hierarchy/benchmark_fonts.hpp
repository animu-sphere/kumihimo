#pragma once

// The pinned fonts as a benchmark borrows them, for the Inspector's own benchmark and the Vulkan one.
#include "../../tools/benchmark/benchmark.hpp"
#include "reference_fonts.hpp"

namespace reference_fonts {

// The pinned fonts of one sample, whose shaping counts as the text stage when it profiles; null for the cells.
class BenchmarkFonts {
public:
    BenchmarkFonts(const Fonts* fonts, kumihimo::FrameProfiler* profiler) : fonts_(fonts) {
        if (!fonts || !profiler) return;
        timed_ = *fonts;
        timed_->shaper = std::make_shared<kumihimo::benchmark::TimedText>(*fonts->shaper, *profiler);
    }
    operator const Fonts*() const { return timed_ ? &*timed_ : fonts_; }

private:
    const Fonts* fonts_;
    std::optional<Fonts> timed_;
};

} // namespace reference_fonts
