#include "installed_consumer_shaders.hpp" // Generated with the shader set.
#include <kumihimo/style/shader_set.hpp>
#include <kumihimo/ui/typed_shader.hpp>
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

} // namespace

int main() {
    try {
        // The primitive SPIR-V a host passes in RendererConfig ships with the package.
        const std::filesystem::path primitive = KUMIHIMO_PRIMITIVE_SHADER_DIR;
        for (const char* stage : {"vertex", "batch", "fragment", "image", "backdrop"})
            read_spirv(primitive / ("primitive." + std::string(stage) + ".spv"));

        // The set this consumer compiled with the installed shader functions: its fill, with the editor metadata
        // the installed manifest tool merged, its shape and the shaped fill of both, each with the digest of the
        // artifact beside it.
        const std::filesystem::path shaders = KUMIHIMO_CONSUMER_SHADER_DIR;
        const auto set = kumihimo::load_shader_set(read_file(shaders / "installed_consumer_shaders.json"));
        if (!set || set.value->shaders.size() != 3) throw std::runtime_error("the shader set does not list 3 shaders");
        kumihimo::ShaderCatalog catalog;
        for (const auto& entry : set.value->shaders) {
            const auto shader = kumihimo::load_compiled_shader(
                entry, [&](std::string_view file) { return read_file(shaders / std::string(file)); });
            if (!shader) throw std::runtime_error(entry.artifact + " does not load");
            for (const auto* declaration : {&shader.value->shape_declaration, &shader.value->fill_declaration})
                if (!kumihimo::verify_shader_artifact(*declaration, shader.value->spirv).empty())
                    throw std::runtime_error("a manifest of " + entry.artifact + " names another artifact");
            kumihimo::declare_shader(catalog, *shader.value);
        }
        const auto& fill = catalog.fills.at("consumer.consumer_fill");
        if (fill.profile != kumihimo::ShaderProfile::fill_v1 || fill.parameters.size() != 1 ||
            fill.parameters[0].name != "alpha" || !fill.parameters[0].editor ||
            fill.parameters[0].editor->label != "Opacity")
            throw std::runtime_error("the fill does not declare the labelled alpha parameter");
        // A request written with the generated handles satisfies the declaration the same build reflected.
        using Fill = consumer::fills::consumer_fill;
        const auto request = kumihimo::authoring::ShaderOf<Fill>().param(Fill::alpha, .5).request();
        if (request.shader != "consumer.consumer_fill" ||
            !kumihimo::check_shader_values(request, fill, "/parameters").empty())
            throw std::runtime_error("the generated handles do not match the fill's declaration");
        const auto& shaped = catalog.shaped_fills.at({"consumer.consumer_shape", "consumer.consumer_fill"});
        if (shaped.shape.parameters != catalog.shapes.at("consumer.consumer_shape").parameters ||
            shaped.fill.parameters != fill.parameters)
            throw std::runtime_error("the shaped fill does not declare its parts' parameters");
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
