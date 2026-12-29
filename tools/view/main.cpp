// kumihimo_view: formats `.kumihimo` view sources, checks views without a host and prints the widget schema.
#include <kumihimo/ui/document_reload.hpp>
#include <kumihimo/ui/view_source.hpp>
#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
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
  kumihimo_view check [--json] [--root <folder>] [--shader <file>=<manifest>]...
                      [--shaped-fill <shape>+<fill>=<shape manifest>,<fill manifest>]...
                      [--output <folder> [--depfile <file>] [--list <file>]] <view.kumihimo>...
  kumihimo_view schema

format writes each source in the canonical .kumihimo form: four spaces per level, one declaration,
  property or child element per line except a body written on one line, one space between tokens,
  no semicolons, at most one blank line, LF line ends. Comments are kept.
  Without an option it prints the formatted source of one file on stdout.
  --check prints the name of each file that is not formatted and changes nothing.
  --write rewrites each file that is not formatted.
  A source that does not parse is reported as <file>:<line>:<column>: <code>: <message> on stderr.

check loads each view with the files it imports, .svg icons included, which resolve within the root folder (by default the view's
  own folder), and checks it without a host. A view that declares its interface is composed against values of
  each declared type: every if arm and for body once, so unknown kinds and properties, wrong values and
  undeclared, misspelled or mistyped names are found wherever they stand. A view without an interface is checked
  for syntax and imports only, which check says on stdout. A file that declares only styles, tokens and themes is
  checked as a style module, by itself. Problems are reported as
  <file>:<line>:<column>: <code>: <message> on stderr, in the file where they stand, and warnings as
  <file>:<line>:<column>: warning: <code>: <message>; a warning alone does not fail the check. A shader fill that
  gives no fallback is a shader_fallback warning: where no backend draws the shader, such as the CPU reference,
  it paints nothing. A bare anchor or target that no element has as its ID, but that names a string of the interface,
  is an element_name warning: write (<name>) to read the string.
  --shader names the parameter manifest the build wrote for a shader a view imports, by the shader's path within
  the root, such as shaders/aurora.slang=build/procedural.aurora.parameters.json, and can be given for each one.
  With any --shader, each shader instance is checked against its manifest as a host checks it, and a shader import
  without one is reported; without --shader, an instance checks only its alias.
  --shaped-fill names the two manifests the build wrote for a shaped fill, the pair of a shape shader and a fill
  shader, by the shaders' paths within the root, such as
  shaders/blob.slang+shaders/aurora.slang=shaped.blob-aurora.shape.parameters.json,shaped.blob-aurora.fill.parameters.json.
  An element or style block giving that shape and fill together, both named by --shader, is checked against the
  pair's manifests instead of the standalone shaders'.
  --json prints one JSON object on stdout instead: {"views": [{"file", "interface", "styles", "files"}],
  "diagnostics": [{"file", "line", "column", "severity", "code", "message"}]}, lines and columns from 1.
  --output, which needs --root, writes each view and every file it imports into the folder at its path within the
  root, when no view has problems; a build copies checked documents this way.
  --depfile writes a Makefile dependency file naming the first written view and every file the views read, so a
  build reruns the check when a view or anything it imports changes, or when the copy of an import is missing: the
  copies of the imports are prerequisites too, and as old as the files they copy.
  --list writes the path of each written file, one a line. Files an earlier list names that are not written any
  more, such as the copy of a file no view imports now, are deleted first.

schema prints the built-in element kinds as JSON on stdout: each kind's properties with their types, whether
  they are required or events, defaults, accepted states and what they take, and what the kind holds, then the
  properties every element takes and those of an Option or Tab entry.

Exit status:
  format: 0 formatted (or written), 1 --check found a file that is not formatted.
  check: 0 no problems, 1 a view has problems.
  2 usage error, unreadable or unwritable file, a manifest that does not load, or (format) a source that does not
  parse.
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

std::string json(std::string_view text) {
    std::string out = "\"";
    for (const unsigned char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c == '\n') {
            out += "\\n";
        } else if (c < 0x20) {
            constexpr char digits[] = "0123456789abcdef";
            out += "\\u00";
            out += digits[c >> 4];
            out += digits[c & 15];
        } else {
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

int schema() {
    std::cout << authoring::save_view_schema();
    return 0;
}

// A path in a Makefile dependency file: spaces and '#' escaped, '$' doubled.
std::string make_path(const std::filesystem::path& path) {
    std::string out;
    for (const char c : std::filesystem::absolute(path).lexically_normal().generic_string()) {
        if (c == ' ' || c == '#') out += '\\';
        if (c == '$') out += '$';
        out += c;
    }
    return out;
}

bool write_file(const std::filesystem::path& path, std::string_view text) {
    std::error_code error;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    if (out.flush()) return true;
    std::cerr << path.string() << ": cannot write the file\n";
    return false;
}

// Deletes the files the earlier list names that `now`, the new one, does not, with the folders under output that
// leaves empty, then writes the new list.
bool replace_list(const std::filesystem::path& list, const std::set<std::u8string>& now) {
    std::ifstream in(list, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        const std::u8string named(line.begin(), line.end());
        if (named.empty() || now.contains(named)) continue;
        const std::filesystem::path stale(named);
        std::error_code error;
        if (!stale.is_absolute() || !std::filesystem::is_regular_file(stale, error)) continue;
        if (!std::filesystem::remove(stale, error)) {
            std::cerr << stale.string() << ": cannot delete the file, which no view imports any more\n";
            return false;
        }
        // remove() leaves a folder that holds anything.
        for (auto folder = stale.parent_path(); std::filesystem::remove(folder, error); folder = folder.parent_path()) {
        }
    }
    in.close();
    std::string text;
    for (const auto& path : now) text.append(path.begin(), path.end()) += '\n';
    return write_file(list, text);
}

// Writes every read file under output at its identity, then the list and the depfile, whose target is the first
// view's copy and whose prerequisites are those files, the shader manifests the check read and the copies of the
// imports, which no build rule makes: a missing one has the check run again.
bool write_documents(const std::filesystem::path& root, const std::filesystem::path& output,
                     const std::optional<std::filesystem::path>& depfile,
                     const std::optional<std::filesystem::path>& list, std::string_view first_view,
                     const std::set<std::string, std::less<>>& views,
                     const std::map<std::string, std::string, std::less<>>& files,
                     const std::vector<std::filesystem::path>& manifests) {
    bool written = true;
    std::error_code error;
    // Files written over their sources are no copies: none is stale and none is a prerequisite of itself.
    const bool copies = !std::filesystem::equivalent(root, output, error);
    std::string rule;
    std::set<std::u8string> now;
    for (const auto& [identity, text] : files) {
        const auto copy = output / identity;
        written = write_file(copy, text) && written;
        rule += " \\\n  " + make_path(root / identity);
        if (!copies) continue;
        now.insert(std::filesystem::absolute(copy).lexically_normal().generic_u8string());
        if (views.contains(identity)) continue;
        // A copy newer than the outputs would have every build check again.
        const auto changed = std::filesystem::last_write_time(root / identity, error);
        if (!error) std::filesystem::last_write_time(copy, changed, error);
        if (!error) rule += " \\\n  " + make_path(copy);
    }
    if (list && copies) written = written && replace_list(*list, now);
    for (const auto& manifest : manifests) rule += " \\\n  " + make_path(manifest);
    if (depfile) written = write_file(*depfile, make_path(output / first_view) + ":" + rule + "\n") && written;
    return written;
}

int check(const std::vector<std::string_view>& args) {
    bool as_json = false;
    std::optional<std::filesystem::path> root, output, depfile, list;
    std::vector<std::filesystem::path> files;
    // Each --shader's declaration, by the shader's identity within the root, and each --shaped-fill's, by the
    // identities of its shape and its fill.
    std::map<std::string, ShaderParameters, std::less<>> manifests;
    std::map<std::pair<std::string, std::string>, ShapedFillDeclaration> pairs;
    std::vector<std::filesystem::path> manifest_files;
    // The declaration a manifest file holds, or none, with the problem printed.
    const auto load = [&](std::string_view file) -> std::optional<ShaderParameters> {
        const std::filesystem::path manifest{std::string(file)};
        std::string text;
        if (!read(manifest, text)) {
            std::cerr << manifest.string() << ": cannot read the file\n";
            return std::nullopt;
        }
        auto loaded = load_shader_parameters(text);
        if (!loaded) {
            for (const auto& diagnostic : loaded.diagnostics)
                std::cerr << manifest.string() << ": " << diagnostic.code << ": " << diagnostic.path << ": "
                          << diagnostic.message << '\n';
            return std::nullopt;
        }
        manifest_files.push_back(manifest);
        return std::move(*loaded.value);
    };
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--json")
            as_json = true;
        else if (args[i] == "--shader") {
            if (++i == args.size()) return usage_error("--shader needs <file>=<manifest>");
            const auto given = args[i];
            const auto equals = given.find('=');
            if (equals == std::string_view::npos || equals == 0 || equals + 1 == given.size())
                return usage_error("--shader needs <file>=<manifest>, such as shaders/aurora.slang=aurora.json");
            auto loaded = load(given.substr(equals + 1));
            if (!loaded) return 2;
            manifests.insert_or_assign(std::string(given.substr(0, equals)), std::move(*loaded));
        } else if (args[i] == "--shaped-fill") {
            constexpr std::string_view form = "--shaped-fill needs <shape>+<fill>=<shape manifest>,<fill manifest>";
            if (++i == args.size()) return usage_error(std::string(form));
            const auto given = args[i];
            const auto equals = given.find('=');
            const auto plus = given.substr(0, equals).find('+');
            const auto comma = equals == std::string_view::npos ? equals : given.find(',', equals);
            if (equals == std::string_view::npos || plus == std::string_view::npos || plus == 0 || plus + 1 == equals ||
                comma == std::string_view::npos || comma == equals + 1 || comma + 1 == given.size())
                return usage_error(std::string(form));
            auto shape = load(given.substr(equals + 1, comma - equals - 1));
            if (!shape) return 2;
            auto fill = load(given.substr(comma + 1));
            if (!fill) return 2;
            pairs.insert_or_assign(
                {std::string(given.substr(0, plus)), std::string(given.substr(plus + 1, equals - plus - 1))},
                ShapedFillDeclaration{std::move(*shape), std::move(*fill)});
        } else if (args[i] == "--root" || args[i] == "--output" || args[i] == "--depfile" || args[i] == "--list") {
            const auto option = args[i];
            if (++i == args.size()) return usage_error(std::string(option) + " needs a path");
            auto& path = option == "--root"      ? root
                         : option == "--output"  ? output
                         : option == "--depfile" ? depfile
                                                 : list;
            path = std::filesystem::path(std::string(args[i]));
        } else if (args[i].starts_with("--"))
            return usage_error("unknown option " + std::string(args[i]));
        else
            files.emplace_back(std::string(args[i]));
    }
    if (files.empty()) return usage_error("expected a .kumihimo view");
    if (output && !root) return usage_error("--output needs --root");
    if (depfile && !output) return usage_error("--depfile needs --output");
    if (list && !output) return usage_error("--list needs --output");
    int status = 0;
    std::string views, problems;
    // Every file the views read, by identity within the root, for --output and --depfile.
    std::map<std::string, std::string, std::less<>> written;
    std::string first_view;
    std::set<std::string, std::less<>> given; // The views' identities.
    for (const auto& path : files) {
        const auto folder = root ? *root : (path.has_parent_path() ? path.parent_path() : std::filesystem::path("."));
        std::error_code error;
        const auto relative =
            std::filesystem::relative(std::filesystem::absolute(path), std::filesystem::absolute(folder), error);
        const auto identity = relative.generic_string();
        if (error || identity.empty() || identity.starts_with("..")) {
            std::cerr << path.string() << ": the view is not inside the root folder\n";
            status = 2;
            continue;
        }
        std::string source;
        if (!read(path, source)) {
            std::cerr << path.string() << ": cannot read the file\n";
            status = 2;
            continue;
        }
        // Every file the view reads, by identity, to locate diagnostics in the file where they stand.
        std::map<std::string, std::string, std::less<>> read_files{{identity, source}};
        const authoring::ViewSources sources = [&](std::string_view file) -> std::optional<std::string> {
            std::string text;
            if (!read(folder / std::filesystem::path(std::string(file)), text)) return std::nullopt;
            read_files.insert_or_assign(std::string(file), text);
            return text;
        };
        // A file that declares nothing but styles, tokens and themes is a style module, checked without a view.
        const auto styles = authoring::LoadedStyles::parse(source, identity, sources);
        const bool is_view = !styles && styles.diagnostics.front().code == "view_styles" &&
                             styles.diagnostics.front().source->location.file == identity;
        const auto loaded = is_view ? authoring::LoadedView::parse(source, identity, sources)
                                    : Result<authoring::LoadedView>{std::nullopt, styles.diagnostics};
        authoring::ViewShaders shaders;
        if (!manifests.empty())
            shaders = [&](std::string_view file) -> std::optional<authoring::ViewShader> {
                const auto found = manifests.find(file);
                if (found == manifests.end()) return std::nullopt;
                return authoring::ViewShader{found->first, found->second};
            };
        authoring::ViewShapedFills shaped_fills;
        if (!pairs.empty())
            shaped_fills = [&](std::string_view shape, std::string_view fill) -> std::optional<ShapedFillDeclaration> {
                const auto found = pairs.find({std::string(shape), std::string(fill)});
                if (found == pairs.end()) return std::nullopt;
                return found->second;
            };
        std::vector<Diagnostic> diagnostics = styles   ? authoring::check_styles(*styles.value, shaders, shaped_fills)
                                              : loaded ? authoring::check_view(*loaded.value, shaders, shaped_fills)
                                                       : loaded.diagnostics;
        const bool interface = loaded && loaded.value->declares_interface();
        std::string listed;
        if (styles || loaded)
            for (const auto& file : styles ? styles.value->files() : loaded.value->files())
                listed += (listed.empty() ? "" : ", ") + json((folder / file).generic_string());
        views += std::string(views.empty() ? "" : ",\n") + "    {\"file\": " + json(path.generic_string()) +
                 ", \"interface\": " + (interface ? "true" : "false") + ", \"styles\": " + (styles ? "true" : "false") +
                 ", \"files\": [" + listed + "]}";
        if (loaded && !interface && !as_json)
            std::cout << path.string() << ": declares no interface; checked syntax and imports only\n";
        for (const auto& diagnostic : diagnostics) {
            const auto file = diagnostic.source ? diagnostic.source->location.file : identity;
            const auto found = read_files.find(file);
            const auto at =
                found == read_files.end()
                    ? TextPosition{}
                    : text_position(found->second, diagnostic.byte_offset.value_or(0)).value_or(TextPosition{});
            const auto shown = (folder / file).generic_string();
            const bool warning = diagnostic.severity == Severity::warning;
            if (as_json)
                problems += std::string(problems.empty() ? "" : ",\n") + "    {\"file\": " + json(shown) +
                            ", \"line\": " + std::to_string(at.line) + ", \"column\": " + std::to_string(at.column) +
                            ", \"severity\": " + (warning ? "\"warning\"" : "\"error\"") +
                            ", \"code\": " + json(diagnostic.code) + ", \"message\": " + json(diagnostic.message) + "}";
            else
                std::cerr << shown << ':' << at.line << ':' << at.column << ": " << (warning ? "warning: " : "")
                          << diagnostic.code << ": " << diagnostic.message << '\n';
        }
        if (status == 0 && std::any_of(diagnostics.begin(), diagnostics.end(), [](const Diagnostic& diagnostic) {
                return diagnostic.severity == Severity::error;
            }))
            status = 1;
        if (first_view.empty()) first_view = identity;
        given.insert(identity);
        written.merge(read_files);
    }
    if (output && status == 0 &&
        !write_documents(*root, *output, depfile, list, first_view, given, written, manifest_files))
        status = 2;
    if (as_json)
        std::cout << "{\n  \"views\": [" << (views.empty() ? "" : "\n" + views + "\n  ") << "],\n  \"diagnostics\": ["
                  << (problems.empty() ? "" : "\n" + problems + "\n  ") << "]\n}\n";
    return status;
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string_view> args(argv + 1, argv + argc);
    if (args.size() == 1 && (args[0] == "--help" || args[0] == "-h")) {
        std::cout << usage;
        return 0;
    }
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY); // Print LF line ends as they are.
#endif
    if (!args.empty() && args[0] == "schema")
        return args.size() == 1 ? schema() : usage_error("schema takes no arguments");
    if (!args.empty() && args[0] == "check") return check(args);
    if (args.empty() || args[0] != "format") return usage_error("expected the format, check or schema command");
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
