#include <kumihimo/style/shader_parameters.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {

template<class T>
bool report(const kumihimo::Result<T>& result, const std::filesystem::path& path) {
    for (const auto& diagnostic : result.diagnostics)
        std::cerr << path << ": " << diagnostic.code << " at " << diagnostic.path << ": " << diagnostic.message << '\n';
    return bool(result);
}

int generate(std::string_view reflected, const std::filesystem::path& sidecar, const std::filesystem::path& manifest) {
    const auto declaration = kumihimo::load_shader_parameters(reflected);
    if (!report(declaration, manifest)) return 1;
    std::ifstream input(sidecar, std::ios::binary);
    // Read one byte beyond the limit so the shared parser can report an oversized sidecar.
    std::string source(kumihimo::max_serialized_shader_parameters_bytes + 1, '\0');
    input.read(source.data(), static_cast<std::streamsize>(source.size()));
    if (!input.eof() && !input) {
        std::cerr << "Cannot read " << sidecar << '\n';
        return 1;
    }
    source.resize(static_cast<std::size_t>(input.gcount()));
    const auto annotated = kumihimo::apply_shader_parameter_editor_metadata(*declaration.value, source);
    if (!report(annotated, sidecar)) return 1;
    const auto serialized = kumihimo::save_shader_parameters(*annotated.value);
    if (!report(serialized, manifest)) return 1;
    std::ofstream output(manifest, std::ios::binary);
    output << *serialized.value;
    output.close();
    if (!output) {
        std::cerr << "Cannot write " << manifest << '\n';
        return 1;
    }
    return 0;
}

} // namespace

#ifdef _MSC_VER
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    if (argc != 4) {
        std::cerr << "Usage: kumihimo_shader_parameter_manifest <reflected JSON> <metadata path> <manifest path>\n";
        return 1;
    }
    // Reflected names and manifest enumeration names are ASCII.
    std::string reflected;
    for (const auto c : std::basic_string_view(argv[1])) {
        if (static_cast<unsigned>(c) > 0x7f) {
            std::cerr << "Use ASCII identifiers for reflected shader parameter names.\n";
            return 1;
        }
        reflected.push_back(static_cast<char>(c));
    }
    return generate(reflected, argv[2], argv[3]);
}
