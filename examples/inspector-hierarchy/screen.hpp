#pragma once

// The Inspector's launch screen for another host, such as the Vulkan benchmark. main.cpp implements it when it is
// compiled with KUMIHIMO_EXAMPLE_LIBRARY, which leaves out its own checks, snapshots and window.
#include <kumihimo/render/draw_list.hpp>
#include <chrono>
#include <cstddef>
#include <memory>
#include <string_view>

namespace kumihimo {
class FrameProfiler;
}
namespace reference_fonts {
struct Fonts;
}
namespace kumihimo::examples {

class InspectorScreen {
public:
    // Borrows both when given. Without fonts its text is fixed cells. `mixed` gives every item a Japanese and Latin
    // name, and the shown one notes of both that wrap.
    explicit InspectorScreen(FrameProfiler* profiler = nullptr, const reference_fonts::Fonts* fonts = nullptr,
                             bool mixed = false);
    ~InspectorScreen();
    InspectorScreen(const InspectorScreen&) = delete;
    InspectorScreen& operator=(const InspectorScreen&) = delete;

    Size viewport() const;
    const UiDrawList& paint() const; // Of the frame it presents, until the next hover.
    std::size_t elements() const;
    // Moves the pointer to the center of an element, by author ID, and presents the frame of that time.
    void hover(std::string_view id, std::chrono::microseconds at);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kumihimo::examples
