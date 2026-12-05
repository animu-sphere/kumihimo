#include <kumihimo/ui/document_reload.hpp>
#include <kumihimo/ui/serialization.hpp>
#include "../check.hpp"
#include <iostream>
#include <memory>

using namespace kumihimo;
using kumihimo::test::check;

namespace {
std::unique_ptr<UiTree> tree(std::string_view json) {
    auto document = load_document(json, {{"go"}});
    check(bool(document), "Fixture document loads");
    auto created = UiTree::create(*document.value, {{"go"}});
    check(bool(created), "Fixture tree is created");
    return std::move(*created.value);
}

void positions() {
    const std::string text = "{\n  \"text\": \"日本語\",\r\n\"x\": 1}";
    check(text_position(text, 0) == TextPosition{1, 1}, "The first byte is line 1, column 1");
    check(text_position(text, 1) == TextPosition{1, 2}, "The line feed itself stays on its line");
    check(text_position(text, 2) == TextPosition{2, 1}, "A line feed starts the next line at column 1");
    const auto japanese = text.find("日");
    check(text_position(text, japanese) == TextPosition{2, 12}, "ASCII bytes advance one column each");
    check(text_position(text, japanese + 3) == TextPosition{2, 13}, "A three-byte character advances one column");
    check(text_position(text, japanese + 1) == TextPosition{2, 12},
          "An offset inside a character names that character");
    check(text_position(text, text.find("\"x\"")) == TextPosition{3, 1},
          "A carriage return before the line feed stays on the line it ends");
    check(text_position(text, text.size()) == TextPosition{3, 8}, "The end of the text has a position");
    check(!text_position(text, text.size() + 1), "An offset past the end has none");
    check(text_position("", 0) == TextPosition{1, 1}, "Empty text has a position at its end");

    const std::string invalid = "a\xff\xc3(b";
    check(text_position(invalid, 2) == TextPosition{1, 3} && text_position(invalid, 3) == TextPosition{1, 4} &&
              text_position(invalid, 4) == TextPosition{1, 5},
          "Bytes that are not valid UTF-8 advance one column each");
    const std::string surrogate = "\xed\xa0\x80z";
    check(text_position(surrogate, 3) == TextPosition{1, 4}, "An encoded surrogate is not one character");
    const std::string emoji = "\xf0\x9f\x98\x80z";
    check(text_position(emoji, 4) == TextPosition{1, 2}, "A four-byte character advances one column");
}

// Located load diagnostics point at the edited text, which is how a host reports a rejected reload.
void diagnostic_positions() {
    const std::string source = "{\"version\":1,\n\"root\":{\"type\":\"Box\",\n\"events\":{\"activate\":\"stop\"}}}";
    const auto loaded = load_document_with_sources(source, "menu.ui.json", {{"go"}});
    check(!loaded && !loaded.diagnostics.empty(), "An unknown action rejects the candidate");
    const auto& diagnostic = loaded.diagnostics.front();
    check(diagnostic.source.has_value() && diagnostic.byte_offset.has_value(), "The rejection carries a source");
    check(text_position(source, diagnostic.source->location.span.begin) == TextPosition{3, 22},
          "The rejected action value is located by line and column");

    const std::string syntax = "{\"version\":1,\n\"root\":{\"type\":\"Box\",}}";
    const auto broken = load_document_with_sources(syntax, "menu.ui.json");
    check(!broken && broken.diagnostics.front().byte_offset, "A syntax error has a parser offset");
    const auto at = text_position(syntax, *broken.diagnostics.front().byte_offset);
    check(at && at->line == 2, "The parser offset of a syntax error maps onto its line");
}

void matches() {
    const auto before = tree(R"({"version":1,"root":{"type":"Box","id":"screen","children":[
        {"type":"Box","id":"list","children":[
            {"type":"Box","id":"start","events":{"activate":"go"}},
            {"type":"Box","id":"quit","events":{"activate":"go"}}]},
        {"type":"Text","id":"title","properties":{"text":"Menu"}},
        {"type":"Box"}]}})");
    // Quit moves ahead of Start, Start loses its ID, the title becomes a Box, and a new node appears.
    const auto after = tree(R"({"version":1,"root":{"type":"Box","id":"screen","children":[
        {"type":"Box"},
        {"type":"Box","id":"list","children":[
            {"type":"Box","id":"quit","events":{"activate":"go"}},
            {"type":"Box","events":{"activate":"go"}},
            {"type":"Box","id":"options"}]},
        {"type":"Box","id":"title"}]}})");
    const auto matched = match_author_ids(*before, *after);
    check(matched.size() == after->size(), "One entry per node of the next tree");
    const auto from = [&](const char* id) { return before->find(id); };
    const auto at = [&](const char* id) { return matched[after->find(id)->index]; };
    check(matched[0] == from("screen") && at("list") == from("list") && at("quit") == from("quit"),
          "Nodes keep their match by author ID wherever they move");
    check(!matched[1] && !matched[after->find("quit")->index + 1], "Unnamed nodes have no match");
    check(!at("options"), "A new author ID has no match");
    check(!at("title"), "A node whose kind changed has no match");
    for (const auto& match : matched)
        check(!match || match->tree == before->root().tree, "Matches are handles of the previous tree");

    const auto self = match_author_ids(*before, *before);
    for (std::uint32_t i = 0; i < before->size(); ++i)
        check(before->get({before->root().tree, i})->id ? self[i] == NodeHandle{before->root().tree, i} : !self[i],
              "A tree matches each of its named nodes to itself");
}
} // namespace

int main() {
    try {
        positions();
        diagnostic_positions();
        matches();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Document reload tests passed\n";
}
