#pragma once

// The UI Kit's launch screen for another host, such as the Vulkan benchmark. main.cpp implements it when it is
// compiled with KUMIHIMO_EXAMPLE_LIBRARY, which leaves out its own checks and snapshots.
#include <kumihimo/ui/runtime.hpp>
#include <memory>
#include <string_view>

namespace kumihimo::examples {

class UiKitScreen {
public:
    explicit UiKitScreen(FrameProfiler* profiler = nullptr); // Borrowed by the runtime when given.
    ~UiKitScreen();
    UiKitScreen(const UiKitScreen&) = delete;
    UiKitScreen& operator=(const UiKitScreen&) = delete;

    authoring::Runtime& app();
    Point center(std::string_view id); // Of an element's border box, by author ID.

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kumihimo::examples
