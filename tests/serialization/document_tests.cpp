#include <kumihimo/ui/serialization.hpp>
#include <kumihimo/ui/tree.hpp>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
void check(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}
bool has(const std::vector<kumihimo::Diagnostic>& diagnostics, std::string_view code, std::string_view path) {
    for (const auto& diagnostic : diagnostics) {
        if (diagnostic.code == code && diagnostic.path == path && !diagnostic.message.empty() &&
            diagnostic.severity == kumihimo::Severity::error)
            return true;
    }
    return false;
}
void rejected(std::string_view source, std::string_view code, std::string_view path) {
    const auto result = kumihimo::load_document(source);
    check(!result, "Invalid source returned a usable document");
    check(has(result.diagnostics, code, path), std::string("Missing expected diagnostic: ") + std::string(code));
    check(result.diagnostics.front().byte_offset.has_value(), "Parsed diagnostic has no source offset");
}

void round_trip_and_handles() {
    std::ifstream file(std::string(KUMIHIMO_FIXTURE_DIR) + "/menu.json", std::ios::binary);
    check(file.good(), "Fixture missing");
    const std::string canonical{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const kumihimo::ValidationContext context{{"start_game", "back"}};
    auto loaded = kumihimo::load_document(canonical, context);
    check(static_cast<bool>(loaded), "Fixture failed validation");
    auto saved = kumihimo::save_document(*loaded.value, context);
    check(static_cast<bool>(saved) && *saved.value == canonical, "Canonical fixture formatting changed");
    const auto restored = kumihimo::load_document(*saved.value, context);
    check(static_cast<bool>(restored) && *restored.value == *loaded.value, "Semantic round trip lost data");
    check(kumihimo::save_document(*restored.value, context).value == saved.value, "Repeated serialization changed");

    // Object ordering, whitespace, and omitted defaults normalize to one representation.
    const auto reordered = kumihimo::load_document(
        R"({"version":1,"root":{"type":"Box","properties":{},"events":{},"children":[],"classes":[],"extensions":{}}})");
    check(static_cast<bool>(reordered), "Explicit defaults rejected");
    check(kumihimo::save_document(*reordered.value).value == kumihimo::save_document(kumihimo::UiDocument{}).value,
          "Equivalent empty documents differ");

    auto first = kumihimo::UiTree::create(*loaded.value, context);
    auto second = kumihimo::UiTree::create(*loaded.value, context);
    check(static_cast<bool>(first) && static_cast<bool>(second), "Tree creation failed");
    auto& tree = **first.value;
    const auto root = tree.root();
    check(tree.size() == 3, "Tree size differs");
    const auto children = tree.children(root);
    check(children.size() == 2 && tree.get(children[0])->id == "title" && tree.get(children[1])->id == "start",
          "Child order lost");
    check(tree.find("start") == children[1] && !tree.find("missing"), "Author-ID lookup differs");
    check(tree.get({root.tree, 999}) == nullptr && tree.children({}).empty(), "Invalid handle accepted");
    check((*second.value)->get(root) == nullptr, "Foreign tree handle accepted");
    first.value->reset();
    auto replacement = kumihimo::UiTree::create(*loaded.value, context);
    check((*replacement.value)->get(root) == nullptr, "Expired tree handle reused");
    loaded.value->root.id = "changed";
    check((*replacement.value)->document().root.id == "menu", "Snapshot aliases mutable authoring data");
}

void semantic_errors() {
    kumihimo::UiDocument invalid;
    invalid.version = 2;
    invalid.root.id = "duplicate";
    invalid.root.properties["focusable"] = std::string("true");
    invalid.root.properties["labelled_by"] = kumihimo::NodeReference{"absent"};
    invalid.root.events["activate"] = "missing_action";
    kumihimo::UiNode child;
    child.id = "duplicate";
    child.kind = kumihimo::NodeKind::text;
    invalid.root.children.push_back(child);
    const auto errors = kumihimo::validate(invalid);
    check(has(errors, "unsupported_version", "/version"), "Version error missing");
    check(has(errors, "property_type", "/root/properties/focusable"), "Property error missing");
    check(has(errors, "duplicate_id", "/root/children/0/id"), "Duplicate ID error missing");
    check(has(errors, "invalid_reference", "/root/properties/labelled_by/ref"), "Reference error missing");
    check(has(errors, "unknown_action", "/root/events/activate"), "Action error missing");
    check(has(errors, "missing_property", "/root/children/0/properties/text"), "Text property error missing");
    check(!kumihimo::save_document(invalid) && !kumihimo::UiTree::create(invalid), "Invalid authoring data accepted");

    rejected(R"({"version":1,"root":{"type":"Box","properties":{"focusable":0}}})", "property_type",
             "/root/properties/focusable");
    const auto type_error =
        kumihimo::load_document(R"({"version":1,"root":{"type":"Box","properties":{"focusable":0}}})");
    check(type_error.diagnostics.front().byte_offset == 60, "Property source offset differs");
    rejected(R"({"version":1,"root":{"type":"Box","properties":{"text":"x"}}})", "unknown_property",
             "/root/properties/text");
    rejected(R"({"version":1,"root":{"type":"Text","properties":{"text":"x"},"children":[{"type":"Box"}]}})",
             "invalid_children", "/root/children");
    rejected(R"({"version":1,"root":{"type":"Box","properties":{"labelled_by":{"ref":"absent"}}}})",
             "invalid_reference", "/root/properties/labelled_by/ref");
    rejected(R"({"version":1,"root":{"type":"Box","children":[{"type":"Box","id":"x"},{"type":"Box","id":"x"}]}})",
             "duplicate_id", "/root/children/1/id");
    rejected(R"({"version":1,"root":{"type":"Box","events":{"click":"x"}}})", "unknown_event", "/root/events/click");
    rejected(R"({"version":1,"root":{"type":"Box","extensions":{"editor":{}}}})", "invalid_extension",
             "/root/extensions/editor");
    rejected(R"({"version":1,"root":{"type":"Box","id":""}})", "invalid_identifier", "/root/id");
    rejected(R"({"version":1,"root":{"type":"Box","classes":["x","x"]}})", "duplicate_class", "/root/classes/1");
    rejected(R"({"version":1,"root":{"type":"Box","properties":{"bad/name~":true}}})", "unknown_property",
             "/root/properties/bad~1name~0");
}

void syntax_and_schema() {
    rejected("", "json_syntax", "");
    rejected("[]", "schema_type", "");
    rejected("{}", "missing_field", "/version");
    rejected(R"({"version":1})", "missing_field", "/root");
    rejected(R"({"version":true,"root":{"type":"Box"}})", "schema_type", "/version");
    rejected(R"({"version":1.5,"root":{"type":"Box"}})", "schema_type", "/version");
    rejected(R"({"version":4294967296,"root":{"type":"Box"}})", "schema_type", "/version");
    rejected(R"({"version":2,"root":{"type":"Box"}})", "unsupported_version", "/version");
    rejected(R"({"version":1,"root":{"type":"Button"}})", "unknown_node_kind", "/root/type");
    rejected(R"({"version":1,"root":{"type":"Box","typo":1}})", "unknown_field", "/root/typo");
    rejected(R"({"version":1,"root":{"type":"Box","children":{}}})", "schema_type", "/root/children");
    rejected(R"({"version":1,"root":{"type":"Box","properties":{"focusable":null}}})", "property_type",
             "/root/properties/focusable");
    rejected(R"({"version":1,"root":{"type":"Box","properties":{"labelled_by":{"ref":3}}}})", "schema_type",
             "/root/properties/labelled_by/ref");
    rejected(R"({"version":1,"version":1})", "duplicate_member", "/version");
    rejected(R"({"version":1,"\u0076ersion":1})", "duplicate_member", "/version");
    rejected(R"({"version":01})", "json_syntax", "");
    rejected(R"({"version":1.})", "json_syntax", "/version");
    rejected(R"({"version":1e+})", "json_syntax", "/version");
    rejected(R"({"version":1e999})", "invalid_number", "/version");
    rejected(R"({"version":NaN})", "json_syntax", "/version");
    rejected(R"({"version":1,})", "json_syntax", "");
    rejected(R"({"version":1} trailing)", "json_syntax", "");
    rejected(R"({"version":1,"root":{"type":"Box","id":"\q"}})", "json_syntax", "/root/id");
    rejected(R"({"version":1,"root":{"type":"Box","id":"\ud800"}})", "invalid_unicode", "/root/id");
    rejected(R"({"version":1,"root":{"type":"Box","id":"\udc00"}})", "invalid_unicode", "/root/id");
    rejected(std::string("{\"bad\":\"") + '\xff' + "\"}", "invalid_utf8", "");
    rejected(std::string("{\"bad\":\"") + "\xc0\xaf" + "\"}", "invalid_utf8", "");
    rejected(std::string("{\"bad\":\"") + "\xed\xa0\x80" + "\"}", "invalid_utf8", "");
    rejected(std::string("{\"bad\":\"") + "\xf4\x90\x80\x80" + "\"}", "invalid_utf8", "");
}

void metadata_and_limits() {
    const auto unicode = kumihimo::load_document(
        R"({"version":1,"root":{"type":"Text","properties":{"text":"\u65e5\u672c\ud83d\ude00\u0000\n\t\"\\/"}}})");
    check(static_cast<bool>(unicode), "Unicode escapes rejected");
    const auto& text = std::get<std::string>(unicode.value->root.properties.at("text"));
    check(text.substr(0, 10) == "日本😀" && text[10] == '\0', "Unicode decoding differs");
    const auto saved_unicode = kumihimo::save_document(*unicode.value);
    check(kumihimo::load_document(*saved_unicode.value).value == unicode.value, "Control/Unicode round trip differs");

    kumihimo::UiDocument numbers;
    numbers.extensions["test:values"] = kumihimo::JsonValue{kumihimo::JsonValue::Array{
        kumihimo::JsonValue{-0.0}, kumihimo::JsonValue{0.1}, kumihimo::JsonValue{std::numeric_limits<double>::max()},
        kumihimo::JsonValue{std::numeric_limits<double>::denorm_min()}}};
    auto saved = kumihimo::save_document(numbers);
    check(static_cast<bool>(saved) && kumihimo::load_document(*saved.value).value == numbers,
          "Binary64 values lost precision");
    numbers.extensions["test:bad"] = kumihimo::JsonValue{std::numeric_limits<double>::infinity()};
    check(!kumihimo::save_document(numbers), "Non-finite metadata accepted");
    numbers.extensions.erase("test:bad");
    numbers.root.id = std::string("\xff");
    check(!kumihimo::UiTree::create(numbers), "Invalid builder UTF-8 accepted");

    kumihimo::UiDocument metadata_depth;
    kumihimo::JsonValue nested{false};
    // Root-node extension value is JSON depth 3; deepest scalar is depth 256.
    for (std::size_t i = 3; i < kumihimo::max_json_depth; ++i)
        nested = kumihimo::JsonValue{kumihimo::JsonValue::Array{std::move(nested)}};
    metadata_depth.root.extensions["test:deep"] = nested;
    saved = kumihimo::save_document(metadata_depth);
    check(static_cast<bool>(saved) && static_cast<bool>(kumihimo::load_document(*saved.value)),
          "Allowed metadata depth rejected");
    metadata_depth.root.extensions["test:deep"] = kumihimo::JsonValue{kumihimo::JsonValue::Array{std::move(nested)}};
    check(!kumihimo::save_document(metadata_depth), "Excessive metadata depth accepted");

    kumihimo::UiDocument deep;
    auto* node = &deep.root;
    for (std::size_t i = 1; i < kumihimo::max_document_depth; ++i) {
        node->children.emplace_back();
        node = &node->children.back();
    }
    saved = kumihimo::save_document(deep);
    check(static_cast<bool>(saved) && static_cast<bool>(kumihimo::load_document(*saved.value)),
          "Allowed depth rejected");
    node->children.emplace_back();
    check(!kumihimo::save_document(deep) && !kumihimo::UiTree::create(deep), "Excessive node depth accepted");
    std::string deep_source = R"({"version":1,"root":)";
    for (std::size_t i = 0; i < kumihimo::max_document_depth; ++i) deep_source += R"({"type":"Box","children":[)";
    deep_source += R"({"type":"Box"})";
    for (std::size_t i = 0; i < kumihimo::max_document_depth; ++i) deep_source += "]}";
    deep_source += '}';
    check(!kumihimo::load_document(deep_source), "Excessive serialized node depth accepted");
    auto json_depth = kumihimo::load_document(std::string(300, '[') + "0" + std::string(300, ']'));
    check(!json_depth && json_depth.diagnostics.front().code == "depth_limit", "JSON nesting limit missing");

    kumihimo::UiDocument wide;
    wide.root.children.resize(kumihimo::max_document_nodes - 1);
    check(kumihimo::validate(wide).empty(), "Allowed node count rejected");
    wide.root.children.emplace_back();
    check(has(kumihimo::validate(wide), "node_limit", "/root"), "Node limit missing");
    wide.root.children.clear();
    kumihimo::UiNode huge;
    huge.kind = kumihimo::NodeKind::text;
    huge.properties["text"] = std::string(kumihimo::max_serialized_bytes, 'x');
    wide.root.children.push_back(std::move(huge));
    check(!kumihimo::save_document(wide), "Output byte limit missing");
    rejected(std::string(kumihimo::max_serialized_bytes + 1, ' '), "size_limit", "");
}

// A document copied from a tree shares its nodes until either is changed, which the other never shows.
void node_lists() {
    using kumihimo::NodeList;
    using kumihimo::UiNode;
    const auto ids = [](const NodeList& nodes) {
        std::string result;
        for (const auto& node : nodes) result += *node.id;
        return result;
    };
    const NodeList none;
    check(none.empty() && none.size() == 0 && none.begin() == none.end() && NodeList{} == none &&
              NodeList(none).empty(),
          "An empty list differs");
    NodeList list{{.id = "a"}, {.id = "b"}, {.id = "c"}};
    list.insert(list.begin() + 1, UiNode{.id = "d"});
    list.push_back({.id = "e"});
    list.emplace_back().id = "f";
    check(ids(list) == "adbcef" && *list.front().id == "a" && *list.at(5).id == "f" && *list.rbegin()->id == "f",
          "Added nodes differ");
    const auto after = list.erase(list.begin() + 2);
    check(*after->id == "c", "The node after a removed one differs");
    const auto last = list.erase(list.begin() + 3, list.end());
    check(last == list.end() && ids(list) == "adc", "Removed nodes differ");
    list.pop_back();
    check(erase_if(list, [](const UiNode& node) { return node.id == "a"; }) == 1 && ids(list) == "d",
          "Nodes removed by a predicate differ");
    list.resize(2);
    check(list.size() == 2 && !list.back().id, "A resized list differs");
    bool thrown = false;
    try {
        (void)std::as_const(list).at(2);
    } catch (const std::out_of_range&) {
        thrown = true;
    }
    check(thrown, "An index past the list must throw");
    check(NodeList(std::vector<UiNode>(3)).size() == 3, "A list made from a vector differs");

    // A copy of an ordinary document is its own at once, also for references taken before it was made.
    kumihimo::UiDocument document;
    document.root.children = {{.id = "one", .children = {{.id = "deep"}}}, {.id = "two"}};
    auto& early = document.root.children[0].children[0];
    const auto copied = document;
    early.id = "changed";
    check(copied.root.children[0].children[0].id == "deep", "A copy must not follow the original");
    early.id = "deep";

    const auto tree = std::move(*kumihimo::UiTree::create(document).value);
    early.id = "later";
    check(tree->document() == copied, "A tree must keep the document it was made from");
    const auto& nodes = tree->document().root.children;
    auto first = tree->document(), second = first;
    check(std::as_const(first).root.children.begin() == nodes.begin(), "A tree's copies must share its nodes");
    first.root.children[0].children[0].id = "mine";
    check(tree->document() == copied && second == copied && first.root.children[0].children[0].id == "mine",
          "Changing a copy must change nothing else");
    auto& own = first.root.children[1];
    const auto third = first;
    own.id = "again";
    check(third.root.children[1].id == "two", "A changed copy's own copies must not follow it");
    second.root.children.clear();
    second.root.children.push_back({.id = "new"});
    check(tree->document() == copied && tree->get(*tree->find("deep")) == &nodes[0].children[0],
          "A tree's nodes must stay where they are");
}
}

int main() {
    try {
        node_lists();
        round_trip_and_handles();
        semantic_errors();
        syntax_and_schema();
        metadata_and_limits();
        std::cout << "Document, serialization, diagnostics, Unicode, limits and handle and node list checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
