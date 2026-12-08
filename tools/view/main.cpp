// kumihimo_view: formats `.kumihimo` view sources and checks that they are formatted.
#include <kumihimo/ui/document_reload.hpp>
#include <kumihimo/ui/view_source.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

using namespace kumihimo;

constexpr std::string_view usage = R"(Usage:
  kumihimo_view format [--check | --write] <file.kumihimo>...

format writes each source in the canonical .kumihimo form: four spaces per level, one declaration,
  property or child element per line except a body written on one line, one space between tokens,
  no semicolons, at most one blank line, LF line ends. Comments are kept.
  Without an option it prints the formatted source of one file on stdout.
  --check prints the name of each file that is not formatted and changes nothing.
  --write rewrites each file that is not formatted.
  A source that does not parse is reported as <file>:<line>:<column>: <code>: <message> on stderr.

Exit status:
  0 formatted (or written), 1 --check found a file that is not formatted,
  2 usage error, unreadable or unwritable file, or a source that does not parse.
)";

int usage_error(std::string_view message) {
    std::cerr << "kumihimo_view: " << message << "\n\n" << usage;
    return 2;
}

bool read(const std::filesystem::path& path, std::string& text) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !file.bad();
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string_view> args(argv + 1, argv + argc);
    if (args.size() == 1 && (args[0] == "--help" || args[0] == "-h")) {
        std::cout << usage;
        return 0;
    }
    if (args.empty() || args[0] != "format") return usage_error("expected the format command");
    bool check = false, write = false;
    std::vector<std::filesystem::path> files;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--check")
            check = true;
        else if (args[i] == "--write")
            write = true;
        else if (args[i].starts_with("--"))
            return usage_error("unknown option " + std::string(args[i]));
        else
            files.emplace_back(std::string(args[i]));
    }
    if (check && write) return usage_error("--check and --write exclude each other");
    if (files.empty()) return usage_error("expected a .kumihimo file");
    if (!check && !write && files.size() != 1)
        return usage_error("print one file at a time, or use --check or --write");

#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY); // Print LF line ends as they are.
#endif
    int status = 0;
    for (const auto& path : files) {
        std::string source;
        if (!read(path, source)) {
            std::cerr << path.string() << ": cannot read the file\n";
            status = 2;
            continue;
        }
        const auto name = path.filename().string();
        const auto formatted = authoring::format_view(source, name);
        if (!formatted) {
            for (const auto& diagnostic : formatted.diagnostics) {
                const auto at = text_position(source, diagnostic.byte_offset.value_or(0)).value_or(TextPosition{});
                std::cerr << path.string() << ':' << at.line << ':' << at.column << ": " << diagnostic.code << ": "
                          << diagnostic.message << '\n';
            }
            status = 2;
            continue;
        }
        if (!check && !write) {
            std::cout << *formatted.value;
            continue;
        }
        if (*formatted.value == source) continue;
        if (check) {
            std::cout << path.string() << '\n';
            if (status == 0) status = 1;
            continue;
        }
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << *formatted.value;
        if (!out.flush()) {
            std::cerr << path.string() << ": cannot write the file\n";
            status = 2;
        }
    }
    return status;
}
