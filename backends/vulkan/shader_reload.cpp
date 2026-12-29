#include <kumihimo/vulkan/shader_reload.hpp>
#include <fstream>
#include <future>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace kumihimo {
namespace {
using Clock = std::chrono::steady_clock;

// What a poll sees of a file without reading it.
struct Stamp {
    bool exists = false;
    std::filesystem::file_time_type time{};
    std::uintmax_t size = 0;
    bool operator==(const Stamp&) const = default;
};
Stamp stamp(const std::filesystem::path& path) {
    std::error_code error;
    Stamp result;
    result.time = std::filesystem::last_write_time(path, error);
    if (error) return {};
    result.size = std::filesystem::file_size(path, error);
    if (error) return {};
    result.exists = true;
    return result;
}
std::optional<std::string> read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::nullopt;
    std::string bytes{std::istreambuf_iterator<char>(file), {}};
    if (file.bad()) return std::nullopt;
    return bytes;
}
} // namespace

struct VulkanShaderReloader::Impl {
    struct Candidate {
        CompiledShader compiled;
        std::future<Result<VulkanPreparedShader>> prepared; // Its destructor waits for the worker.
    };
    struct Shader {
        ShaderSetEntry entry;
        std::vector<std::string> names; // The artifact, then the manifests.
        std::vector<Stamp> handled, seen;
        Clock::time_point seen_at{};
        std::vector<std::optional<std::string>> offered; // File bytes last read.
        std::optional<Candidate> candidate;
    };
    VulkanRenderer& renderer;
    std::filesystem::path directory;
    VulkanShaderReloadOptions options;
    std::vector<Shader> shaders;
    ShaderCatalog declarations;
    std::optional<Clock::time_point> polled;

    std::vector<Stamp> stamps(const Shader& shader) const {
        std::vector<Stamp> result;
        for (const auto& name : shader.names) result.push_back(stamp(directory / name));
        return result;
    }
    std::vector<std::optional<std::string>> contents(const Shader& shader) const {
        std::vector<std::optional<std::string>> result;
        for (const auto& name : shader.names) result.push_back(read(directory / name));
        return result;
    }
    // The shader that its offered bytes hold.
    static Result<CompiledShader> compile(const Shader& shader) {
        return load_compiled_shader(shader.entry, [&](std::string_view file) -> std::optional<std::string> {
            for (std::size_t i = 0; i < shader.names.size(); ++i)
                if (shader.names[i] == file) return shader.offered[i];
            return std::nullopt;
        });
    }
    static VulkanShaderReport report(const Shader& shader, VulkanShaderOutcome outcome,
                                     std::vector<Diagnostic> diagnostics = {}) {
        return {shader.entry, outcome, std::move(diagnostics)};
    }
    static std::vector<Diagnostic> failure(const std::exception& error) {
        return {{"vulkan_failure", Severity::error, "/fragment_spirv", error.what(), {}}};
    }
    // True once when the files differ from the last handled ones and have stayed the same for the settle interval.
    bool settled(Shader& shader, Clock::time_point now) const {
        auto current = stamps(shader);
        if (current != shader.seen) {
            shader.seen = std::move(current);
            shader.seen_at = now;
            return false;
        }
        if (shader.seen == shader.handled || now - shader.seen_at < options.settle) return false;
        shader.handled = shader.seen;
        return true;
    }
    // Reads the settled files and starts preparing them. A report means that they do not load.
    std::optional<VulkanShaderReport> offer(Shader& shader) {
        auto bytes = contents(shader);
        if (bytes == shader.offered) return std::nullopt;
        shader.offered = std::move(bytes);
        auto compiled = compile(shader);
        if (!compiled) return report(shader, VulkanShaderOutcome::invalid, std::move(compiled.diagnostics));
        auto prepared = std::async(
            std::launch::async, [&target = renderer, copy = *compiled.value] { return target.prepare_shader(copy); });
        shader.candidate = Candidate{std::move(*compiled.value), std::move(prepared)};
        return std::nullopt;
    }
    VulkanShaderReport publish(Shader& shader, const Accept& accept) {
        auto candidate = std::move(*shader.candidate);
        shader.candidate.reset();
        Result<VulkanPreparedShader> prepared;
        try {
            prepared = candidate.prepared.get();
        } catch (const std::exception& error) {
            return report(shader, VulkanShaderOutcome::refused_by_renderer, failure(error));
        }
        if (!prepared) return report(shader, VulkanShaderOutcome::refused_by_renderer, std::move(prepared.diagnostics));
        auto next = declarations;
        declare_shader(next, candidate.compiled);
        if (auto errors = accept(next); !errors.empty())
            return report(shader, VulkanShaderOutcome::refused_by_host, std::move(errors));
        if (auto errors = renderer.register_prepared(std::move(*prepared.value)); !errors.empty()) {
            if (!accept(declarations).empty())
                throw std::logic_error("The host must take back the shader declarations it had accepted.");
            return report(shader, VulkanShaderOutcome::refused_by_renderer, std::move(errors));
        }
        declarations = std::move(next);
        return report(shader, VulkanShaderOutcome::registered);
    }
};

VulkanShaderReloader::VulkanShaderReloader(VulkanRenderer& renderer, ShaderSet shaders, std::filesystem::path directory,
                                           VulkanShaderReloadOptions options)
    : impl_(new Impl{renderer, std::move(directory), options, {}, {}, {}}) {
    for (auto& entry : shaders.shaders) {
        Impl::Shader shader;
        shader.names.push_back(entry.artifact);
        for (const auto* manifest : {&entry.shape_parameters, &entry.fill_parameters, &entry.effect_parameters})
            if (!manifest->empty()) shader.names.push_back(*manifest);
        shader.entry = std::move(entry);
        shader.handled = shader.seen = std::vector<Stamp>(shader.names.size());
        shader.offered.resize(shader.names.size());
        impl_->shaders.push_back(std::move(shader));
    }
}
VulkanShaderReloader::~VulkanShaderReloader() = default;
std::vector<VulkanShaderReport> VulkanShaderReloader::load() {
    std::vector<VulkanShaderReport> reports;
    for (auto& shader : impl_->shaders) {
        shader.candidate.reset();
        shader.handled = shader.seen = impl_->stamps(shader); // Before reading, so that no change is missed.
        shader.offered = impl_->contents(shader);
        auto compiled = Impl::compile(shader);
        if (!compiled) {
            reports.push_back(Impl::report(shader, VulkanShaderOutcome::invalid, std::move(compiled.diagnostics)));
            continue;
        }
        std::vector<Diagnostic> errors;
        try {
            errors = impl_->renderer.register_shader(*compiled.value);
        } catch (const std::exception& error) {
            errors = Impl::failure(error);
        }
        declare_shader(impl_->declarations, *compiled.value);
        const auto outcome =
            errors.empty() ? VulkanShaderOutcome::registered : VulkanShaderOutcome::refused_by_renderer;
        reports.push_back(Impl::report(shader, outcome, std::move(errors)));
    }
    return reports;
}
const ShaderCatalog& VulkanShaderReloader::declarations() const { return impl_->declarations; }
std::vector<VulkanShaderReport> VulkanShaderReloader::poll(Clock::time_point now, const Accept& accept) {
    std::vector<VulkanShaderReport> reports;
    for (auto& shader : impl_->shaders)
        if (shader.candidate &&
            shader.candidate->prepared.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            reports.push_back(impl_->publish(shader, accept));
    if (impl_->polled && now - *impl_->polled < impl_->options.interval) return reports;
    impl_->polled = now;
    // Files that change while their earlier candidate is prepared are offered after it.
    for (auto& shader : impl_->shaders)
        if (!shader.candidate && impl_->settled(shader, now))
            if (auto rejected = impl_->offer(shader)) reports.push_back(std::move(*rejected));
    return reports;
}
bool VulkanShaderReloader::preparing() const {
    for (const auto& shader : impl_->shaders)
        if (shader.candidate) return true;
    return false;
}

} // namespace kumihimo
