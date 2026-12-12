#include <kumihimo/style/shader_parameters.hpp>
#include <kumihimo/vulkan/renderer.hpp>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::string read_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    return {std::istreambuf_iterator<char>(file), {}};
}

std::vector<std::uint32_t> read_spirv(const std::filesystem::path& path) {
    const auto bytes = read_file(path);
    if (bytes.empty() || bytes.size() % 4 != 0) throw std::runtime_error(path.string() + " is not SPIR-V");
    std::vector<std::uint32_t> words(bytes.size() / 4);
    std::memcpy(words.data(), bytes.data(), bytes.size());
    if (words[0] != 0x07230203u) throw std::runtime_error(path.string() + " lacks the SPIR-V magic number");
    return words;
}

kumihimo::ShaderParameters read_manifest(const std::filesystem::path& path) {
    auto loaded = kumihimo::load_shader_parameters(read_file(path));
    if (!loaded) throw std::runtime_error(path.string() + " does not load");
    return std::move(*loaded.value);
}

} // namespace

int main() {
    try {
        // The primitive SPIR-V a host passes in RendererConfig ships with the package.
        const std::filesystem::path primitive = KUMIHIMO_PRIMITIVE_SHADER_DIR;
        for (const char* stage : {"vertex", "batch", "fragment", "image", "backdrop"})
            read_spirv(primitive / ("primitive." + std::string(stage) + ".spv"));

        // The fill this consumer compiled with the installed shader functions, with the editor
        // metadata the installed manifest tool merged and the digest of the artifact beside it.
        const std::filesystem::path shaders = KUMIHIMO_CONSUMER_SHADER_DIR;
        const auto fill = read_manifest(shaders / "fill.parameters.json");
        if (fill.profile != kumihimo::ShaderProfile::fill_v1 || fill.parameters.size() != 1 ||
            fill.parameters[0].name != "alpha" || !fill.parameters[0].editor ||
            fill.parameters[0].editor->label != "Opacity")
            throw std::runtime_error("fill.parameters.json does not declare the labelled alpha parameter");
        if (!kumihimo::verify_shader_artifact(fill, read_spirv(shaders / "fill.spv")).empty())
            throw std::runtime_error("fill.parameters.json names another artifact");
        const auto shaped = read_spirv(shaders / "shaped.spv");
        if (read_manifest(shaders / "shaped.shape.parameters.json").profile != kumihimo::ShaderProfile::sdf_v1 ||
            read_manifest(shaders / "shaped.fill.parameters.json").profile != kumihimo::ShaderProfile::fill_v1)
            throw std::runtime_error("the shaped fill manifests have the wrong profiles");
    } catch (const std::exception& error) {
        std::cerr << "Installed Vulkan consumer: " << error.what() << '\n';
        return 1;
    }

    // Links the installed backend and its Vulkan loader dependency without a
    // device, window or GPU-runtime claim.
    try {
        kumihimo::VulkanRenderer renderer(kumihimo::VulkanContext{});
    } catch (const std::invalid_argument&) {
        std::cout << "Installed Vulkan consumer: shaders compiled and empty host context rejected.\n";
        return 0;
    }
    return 1;
}
