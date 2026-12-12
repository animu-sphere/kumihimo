#include <kumihimo/vulkan/renderer.hpp>
#include <iostream>
#include <stdexcept>

int main() {
    // Links the installed backend and its Vulkan loader dependency without a
    // device, window or GPU-runtime claim.
    try {
        kumihimo::VulkanRenderer renderer(kumihimo::VulkanContext{});
    } catch (const std::invalid_argument&) {
        std::cout << "Installed Vulkan consumer: empty host context rejected.\n";
        return 0;
    }
    return 1;
}
