#pragma once

// Replaces a renderer's shaders while its host runs: watches the files of a shader set, prepares changed ones beside
// the host's frames and publishes them at the host's update point. Building the files stays with the host.

#include <kumihimo/style/shader_set.hpp>
#include <kumihimo/vulkan/renderer.hpp>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

namespace kumihimo {

enum class VulkanShaderOutcome {
    registered,          // The renderer draws with it from the next submission.
    invalid,             // A file is missing, or the artifact or a manifest does not load.
    refused_by_renderer, // Its checks, its pipelines or its capacity.
    refused_by_host,     // The host's acceptance.
};
// What became of one offered shader. A shader that was not registered leaves the previous one, if any, in use.
struct VulkanShaderReport {
    ShaderSetEntry shader;
    VulkanShaderOutcome outcome = VulkanShaderOutcome::registered;
    // Of `invalid`, those of load_compiled_shader; of `refused_by_renderer`, those of registration, or vulkan_failure
    // when creating pipelines failed; of `refused_by_host`, what the host returned.
    std::vector<Diagnostic> diagnostics;
};
struct VulkanShaderReloadOptions {
    // How often poll looks at the files.
    std::chrono::steady_clock::duration interval = std::chrono::milliseconds(100);
    // How long a shader's changed files must stay the same before they are read, since a build writes an artifact and
    // its manifests one after another.
    std::chrono::steady_clock::duration settle = std::chrono::milliseconds(300);
};

class VulkanShaderReloader {
public:
    // Takes the candidate's declarations beside those of the other shaders into the host's runtime, for example with
    // Change::shaders, or returns why it keeps its current ones.
    using Accept = std::function<std::vector<Diagnostic>(const ShaderCatalog&)>;

    // Keeps `shaders`, a valid set whose files lie in `directory`, registered with the renderer. The renderer must
    // outlive the reloader; destroying the reloader waits for a preparation that is running.
    VulkanShaderReloader(VulkanRenderer& renderer, ShaderSet shaders, std::filesystem::path directory,
                         VulkanShaderReloadOptions options = {});
    ~VulkanShaderReloader();
    VulkanShaderReloader(const VulkanShaderReloader&) = delete;
    VulkanShaderReloader& operator=(const VulkanShaderReloader&) = delete;

    // Reads and registers every shader at once, as a host does before its first frame, with one report for each.
    // declarations() then holds each shader that loaded; one that the renderer refused draws its fallback.
    std::vector<VulkanShaderReport> load();
    // The declarations the host last accepted.
    const ShaderCatalog& declarations() const;

    // Call between frames where the runtime may change, on the thread that uses the renderer. Files that changed and
    // settled are read here and prepared on a worker thread, so no frame waits for a pipeline. A prepared shader is
    // offered to `accept` and, once accepted, registered; no frame may be submitted in between. If the renderer then
    // has no room for it, `accept` gets the previous declarations again and must take them, or poll throws
    // std::logic_error. Each shader is replaced alone. Returns one report for each shader decided in this call; a
    // rejected one is offered again only after its files change. Skip calls while a build may be writing the files.
    std::vector<VulkanShaderReport> poll(std::chrono::steady_clock::time_point now, const Accept& accept);
    // Whether a worker still prepares a shader, or a prepared one waits for poll.
    bool preparing() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kumihimo
