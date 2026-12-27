#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace kumihimo {

// Backend-neutral JSON values are used only for preserved extension metadata.
struct JsonValue {
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue, std::less<>>;
    std::variant<std::nullptr_t, bool, double, std::string, Array, Object> value = nullptr;
    bool operator==(const JsonValue&) const = default;
};

// Half-open UTF-8 byte range and an opaque caller-declared file identity.
struct SourceSpan {
    std::size_t begin = 0;
    std::size_t end = 0;
    bool operator==(const SourceSpan&) const = default;
};
struct SourceLocation {
    std::string file;
    SourceSpan span;
    bool operator==(const SourceLocation&) const = default;
};
enum class DiagnosticOrigin { value, point, node, argument, invocation };
struct DiagnosticSource {
    SourceLocation location;
    DiagnosticOrigin origin = DiagnosticOrigin::node;
    bool operator==(const DiagnosticSource&) const = default;
};

enum class Severity { warning, error };
struct Diagnostic {
    std::string code;
    Severity severity = Severity::error;
    std::string path; // JSON-pointer location; empty means the document root.
    std::string message;
    std::optional<std::size_t> byte_offset; // Zero-based UTF-8 offset, when parsed.
    std::optional<DiagnosticSource> source; // Owned tooling origin; absent when unavailable.
    bool operator==(const Diagnostic&) const = default;
};

template<class T> struct Result {
    std::optional<T> value;
    std::vector<Diagnostic> diagnostics;
    explicit operator bool() const noexcept { return value.has_value(); }
};

enum class NodeKind { box, text };
struct NodeReference {
    std::string id;
    bool operator==(const NodeReference&) const = default;
};
using Property = std::variant<bool, double, std::string, NodeReference>;

struct UiNode;
namespace detail {
struct TrustedDocument;
}
// The children of a node, used as a std::vector<UiNode>. The lists of a UiTree's document never change, so copies share
// them, and one that is about to be changed is copied first, one level at a time. Every other copy is a copy.
class NodeList {
public:
    using value_type = UiNode;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using reference = UiNode&;
    using const_reference = const UiNode&;
    using iterator = UiNode*;
    using const_iterator = const UiNode*;
    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    NodeList() noexcept = default;
    NodeList(std::initializer_list<UiNode>);
    NodeList(std::vector<UiNode>);
    NodeList(const NodeList&);
    NodeList(NodeList&&) noexcept = default;
    NodeList& operator=(const NodeList&);
    NodeList& operator=(NodeList&&) noexcept = default;
    ~NodeList() = default;

    size_type size() const noexcept;
    bool empty() const noexcept { return size() == 0; }
    const_iterator begin() const noexcept;
    const_iterator end() const noexcept;
    const_iterator cbegin() const noexcept { return begin(); }
    const_iterator cend() const noexcept { return end(); }
    const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }
    const_reverse_iterator rend() const noexcept { return const_reverse_iterator(begin()); }
    const_reference operator[](size_type) const noexcept;
    const_reference at(size_type) const; // Throws std::out_of_range.
    const_reference front() const noexcept;
    const_reference back() const noexcept;
    // These make the list this one's own first.
    iterator begin();
    iterator end();
    reverse_iterator rbegin() { return reverse_iterator(end()); }
    reverse_iterator rend() { return reverse_iterator(begin()); }
    reference operator[](size_type);
    reference at(size_type);
    reference front();
    reference back();
    void reserve(size_type);
    void resize(size_type);
    void push_back(UiNode);
    template<class... Arguments> reference emplace_back(Arguments&&... arguments);
    void pop_back();
    iterator insert(const_iterator, UiNode);
    iterator erase(const_iterator);
    iterator erase(const_iterator, const_iterator);
    void clear() noexcept { block_.reset(); }
    bool operator==(const NodeList&) const;

private:
    struct Block;
    std::vector<UiNode>& own();
    std::shared_ptr<Block> block_; // Null while empty; never changed once it is shared.
    friend struct detail::TrustedDocument;
};

struct UiNode {
    NodeKind kind = NodeKind::box;
    std::optional<std::string> id;
    std::vector<std::string> classes;
    std::map<std::string, Property, std::less<>> properties;
    std::map<std::string, std::string, std::less<>> events;
    JsonValue::Object extensions;
    NodeList children;
    bool operator==(const UiNode&) const = default;
};

struct NodeList::Block {
    std::vector<UiNode> nodes;
    bool shared = false; // Whether copies of the list hold this block too, as they do the lists below it.
};
inline NodeList::size_type NodeList::size() const noexcept { return block_ ? block_->nodes.size() : 0; }
inline NodeList::const_iterator NodeList::begin() const noexcept { return block_ ? block_->nodes.data() : nullptr; }
inline NodeList::const_iterator NodeList::end() const noexcept { return begin() + size(); }
inline const UiNode& NodeList::operator[](size_type index) const noexcept { return block_->nodes[index]; }
inline const UiNode& NodeList::front() const noexcept { return block_->nodes.front(); }
inline const UiNode& NodeList::back() const noexcept { return block_->nodes.back(); }
template<class... Arguments> UiNode& NodeList::emplace_back(Arguments&&... arguments) {
    return own().emplace_back(std::forward<Arguments>(arguments)...);
}

// As std::erase_if for a std::vector.
template<class Predicate> std::size_t erase_if(NodeList& nodes, Predicate predicate) {
    const auto first = std::remove_if(nodes.begin(), nodes.end(), std::move(predicate));
    const auto removed = static_cast<std::size_t>(nodes.end() - first);
    nodes.erase(first, nodes.end());
    return removed;
}

struct UiDocument {
    std::uint32_t version = 1;
    UiNode root;
    JsonValue::Object extensions;
    bool operator==(const UiDocument&) const = default;
};

// The caller supplies action names. No callbacks or registries live in a document.
struct ValidationContext {
    std::set<std::string, std::less<>> actions;
    bool operator==(const ValidationContext&) const = default;
};

inline constexpr std::size_t max_document_depth = 64;
inline constexpr std::size_t max_tree_depth = 256; // Levels of tree items, whose rows do not nest.
inline constexpr std::size_t max_document_nodes = 10000;
inline constexpr std::size_t max_json_depth = 256;
inline constexpr std::size_t max_serialized_bytes = 4 * 1024 * 1024;

std::vector<Diagnostic> validate(const UiDocument&, const ValidationContext& = {});

} // namespace kumihimo
