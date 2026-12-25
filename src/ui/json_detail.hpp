#pragma once

#include <kumihimo/ui/document.hpp>
#include <cstdint>
#include <span>
#include <string_view>

namespace kumihimo::detail {
bool valid_utf8(std::string_view);
// A subtree of a document, from the preorder index of its root to the one after its last node, that stood as it is at
// the same depth or deeper in a document which is valid against a context with no other actions than this one's.
struct StandingSubtree {
    std::uint32_t index;
    std::uint32_t end;
};
// Validates a document. Subtrees that stand, in preorder and none inside another, are not checked again beyond what
// their place in this document decides; the result is the same without naming them.
std::vector<Diagnostic> validate_document_parts(std::uint32_t, const UiNode&, const JsonValue::Object&,
                                                const ValidationContext&, std::span<const StandingSubtree> = {});
std::string pointer_token(std::string_view);
// The JSON pointer of the node at preorder `index` of the document with this root.
std::string node_pointer(const UiNode& root, std::uint32_t index);

// Shared private JSON machinery. Each format supplies its own byte bound and schema.
struct ParsedJson {
    JsonValue root;
    std::map<std::string, std::size_t, std::less<>> offsets;
};
Result<ParsedJson> parse_json(std::string_view, std::size_t byte_limit, std::size_t value_limit);
void annotate_json(std::vector<Diagnostic>&, const ParsedJson&);
std::string write_json_value(const JsonValue&); // Canonical keys, no trailing newline.
// A UI JSON v1 document object embedded at `path` of another format, validated against `context`.
// Diagnostics are located under `path` without source offsets.
Result<UiDocument> read_document_json(const JsonValue&, const std::string& path, const ValidationContext&);
JsonValue write_document_json(const UiDocument&); // Unvalidated; callers validate first.
}
