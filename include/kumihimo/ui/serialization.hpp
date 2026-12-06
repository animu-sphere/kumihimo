#pragma once

#include <kumihimo/ui/document.hpp>
#include <cstddef>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kumihimo {

// Load and save validate fully; failure never returns a partially usable value.
Result<UiDocument> load_document(std::string_view json, const ValidationContext& = {});
Result<std::string> save_document(const UiDocument&, const ValidationContext& = {});

// Tooling metadata for one resulting node; never encoded as JSON v1 fields.
struct NodeSource {
    std::string pointer; // JSON pointer of the node object, e.g. "/root/children/1".
    SourceSpan span;     // Authored node range; JSON loads include the braces.
    std::map<std::string, SourceSpan, std::less<>> properties; // Property values by encoded name.
    // Absent means DocumentSourceMap::file; a present empty identity stays empty.
    // Lowering resolves child file identities
    // before composition; pointer always addresses the resulting document.
    std::optional<std::string> file;
    bool mapped = true; // False for generated/raw nodes without an authored span.
    // Present properties without a template value span (e.g. reactive mappings).
    std::set<std::string, std::less<>> unmapped_properties;
    // Instance provenance is separate from authored template spans. Argument
    // locations describe supplied expressions, not the bytes of settled values.
    std::optional<SourceLocation> invocation;
    std::map<std::string, SourceLocation, std::less<>> property_arguments;
    std::map<std::string, SourceLocation, std::less<>> event_arguments;
    std::optional<SourceLocation> style_argument;
    bool has_provenance() const {
        return invocation || !property_arguments.empty() || !event_arguments.empty() || style_argument;
    }
    bool operator==(const NodeSource&) const = default;
};

struct DocumentSourceMap {
    std::string file;              // Caller-supplied opaque file identity.
    std::vector<NodeSource> nodes; // Resulting document preorder: index i matches NodeHandle::index.
    bool operator==(const DocumentSourceMap&) const = default;
};

inline constexpr std::size_t max_source_file_bytes = 4096;
std::vector<Diagnostic> validate_source_location(const SourceLocation&, std::string_view path);
// Bounded shape, pointer, file and span validation; does not validate document
// semantics or authenticate source contents. No copying or external reads.
std::vector<Diagnostic> validate_sources(const UiDocument&, const DocumentSourceMap&,
                                         std::string_view path = "/sources");

inline constexpr std::size_t max_source_diagnostics = 4096;
// Atomically replaces tooling origins using document-local diagnostic pointers.
// Validates metadata, not document semantics; accepts rejected document candidates.
// Failure returns errors and leaves diagnostics unchanged. Opens no source file.
std::vector<Diagnostic> locate_diagnostics(const UiDocument&, const DocumentSourceMap&, std::span<Diagnostic>);

struct SourcedDocument {
    UiDocument document;
    DocumentSourceMap sources;
    bool operator==(const SourcedDocument&) const = default;
};

// load_document plus node/property spans and owned diagnostic source ranges.
// Codes/paths/offsets are preserved; file identities satisfy the source-map bound.
Result<SourcedDocument> load_document_with_sources(std::string_view json, std::string file,
                                                   const ValidationContext& = {});

} // namespace kumihimo
