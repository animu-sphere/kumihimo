#include <kumihimo/vulkan/renderer.hpp>
#include <iostream>
#include <stdexcept>

int main() {
    // Force linkage of the backend implementation and its transitive core/SDK
    // dependencies without making a device, window or GPU-runtime claim.
    try {
        kumihimo::VulkanRenderer renderer(kumihimo::VulkanContext{});
    } catch (const std::invalid_argument&) {
        std::cout << "Vulkan source consumer: empty host context rejected.\n";
        return 0;
    }
    return 1;
}
