#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/input/pointer.hpp>
#include <kumihimo/inspection/invariants.hpp>
#include <kumihimo/inspection/semantic_diff.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include "../check.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;
namespace ui = kumihimo::authoring;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics)
            message += error.code + " at " + error.path + ": " + error.message + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}

const ValidationContext actions{{"open.guide", "show.items"}};

// "Press Enter to apply, or read the editing guide." with Enter in bold and a link.
std::vector<ui::RichContent> sample() {
    return {ui::RichSpan{"Press "}, ui::Strong("Enter"), ui::RichSpan{" to apply, or read the "},
            ui::RichLink{"guide", "editing guide", "open.guide"}, ui::RichSpan{"."}};
}

// A RichText at the top of a Column root, built through every stage up to semantics. The placeholder shaper
// advances 8 units per scalar at the default 16-unit size, with 20-unit lines.
struct Fixture {
    ui::Session session;
    ui::Presentation authored;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    explicit Fixture(std::vector<ui::RichContent> content = sample(), ui::RichTextProps props = {.node = {.id = "p"}},
                     Size size = {480, 160}) {
        authored = take(session.lower(ui::Column({ui::RichText(std::move(content), std::move(props))},
                                                 {.id = "root",
                                                  .style = {.align = Align::stretch,
                                                            .height = Dimension::points(size.height),
                                                            .padding = Edges{8, 8, 8, 8},
                                                            .background = Color{1, 1, 1, 1}}}),
                                      actions));
        tree = take(UiTree::create(authored.document, actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles, nullptr, authored.defaults}));
        layout = take(compute_layout({tree.get(), styles, size, &text}));
    }
    SemanticInput semantic() const { return {tree.get(), styles, &layout}; }
    const LayoutBox& box(NodeHandle node) const {
        return *std::find_if(layout.boxes.begin(), layout.boxes.end(),
                             [&](const LayoutBox& box) { return box.node == node; });
    }
    Rect border(std::string_view id) const { return box(*tree->find(id)).border_box; }
    Point center(std::string_view id) const {
        const auto rect = border(id);
        return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
    }
    const UiNode& node(std::string_view id) const { return *tree->get(*tree->find(id)); }
    // The handle of an authored node, found by address.
    NodeHandle handle(const UiNode& node) const {
        for (const auto& box : layout.boxes)
            if (tree->get(box.node) == &node) return box.node;
        throw std::runtime_error("Missing laid-out node");
    }
    const ResolvedStyle& style(const UiNode& node) const { return styles[handle(node).index]; }
    const UiNode& line(int n = 1) const { return node("p-line-" + std::to_string(n)); }
};
bool near(float a, float b, float tolerance = 1e-3f) { return std::abs(a - b) < tolerance; }
float right(Rect rect) { return rect.origin.x + rect.size.width; }
std::string text_of(const UiNode& node) { return std::get<std::string>(node.properties.at("text")); }
std::string role_of(const UiNode& node) {
    const auto found = node.properties.find("collection_role");
    return found == node.properties.end() ? std::string() : std::get<std::string>(found->second);
}
// A unit as text: a Text's text, a link in brackets, an element as `*`, and a Row's parts joined by `|`.
std::string unit(const UiNode& node) {
    if (node.kind == NodeKind::text) return text_of(node);
    if (role_of(node) == "link") return "[" + text_of(node.children.at(0)) + "]";
    if (node.id) return "*";
    std::string out;
    for (const auto& child : node.children) out += (out.empty() ? "" : "|") + unit(child);
    return out;
}
std::vector<std::string> units(const UiNode& line) {
    std::vector<std::string> out;
    for (const auto& child : line.children) out.push_back(unit(child));
    return out;
}

void composition() {
    Fixture f;
    const auto& paragraph = f.node("p");
    check(role_of(paragraph) == "paragraph" && paragraph.events.empty() && paragraph.children.size() == 1 &&
              paragraph.children[0].id == "p-line-1",
          "The paragraph holds one line without bindings");
    // Breaks follow spaces; a span boundary without a space keeps "Enter" with its following space, and the
    // closing period stays with the link.
    check(units(f.line()) == std::vector<std::string>{"Press ", "Enter| ", "to ", "apply, ", "or ", "read ", "the ",
                                                      "[editing guide]|."},
          "The line breaks after spaces and keeps closing punctuation with what it follows");
    const auto& enter = f.line().children[1];
    check(enter.kind == NodeKind::box && !enter.id && enter.children.size() == 2,
          "A unit spanning two spans is an anonymous Row of their Text");
    const auto& link = f.node("p-link-guide");
    check(role_of(link) == "link" && link.events.at("activate") == "open.guide" &&
              link.properties.at("focusable") == Property{true} && link.properties.at("disabled") == Property{false} &&
              link.children.size() == 2 && text_of(link.children[0]) == "editing guide" &&
              link.children[1].id == "p-link-guide-underline" &&
              link.children[1].properties.at("pointer_events") == Property{false},
          "A link is a focusable activate Box holding its Text and a pass-through underline");
    check(validate_sources(f.authored.document, f.authored.sources).empty(), "Generated parts need valid sources");

    // Strong only sets weight 700 on its own Text.
    check(f.style(enter.children[0]).text.weight == 700 && f.style(enter.children[1]).text.weight == 400 &&
              f.style(f.line().children[0]).text.weight == 400,
          "Strong text is bold and the text around it is not");
    const auto accent = std::get<Color>(default_token_value(WidgetToken::accent));
    check(f.style(link.children[0]).color == accent && f.style(link.children[1]).background == accent,
          "Links and their underline read the accent token by default");

    // Span classes and styles, and the link props, reach the parts.
    Fixture custom({ui::RichSpan{"Note: ", {.color = Color{1, 0, 0, 1}}, {"warn"}},
                    ui::RichLink{"more", "More", "open.guide", true}},
                   {.node = {.id = "p", .classes = {"help"}},
                    .link = {.classes = {"jump"}, .style = {.color = Color{0, .5f, 0, 1}}}});
    const auto& note = custom.line().children[0];
    check(units(custom.line()) == std::vector<std::string>{"Note: ", "[More]"} &&
              note.classes == std::vector<std::string>{"warn"} &&
              custom.node("p").classes == std::vector<std::string>{"help"} &&
              custom.node("p-link-more").classes == std::vector<std::string>{"jump"} &&
              custom.node("p-link-more").properties.at("disabled") == Property{true},
          "Span classes, paragraph classes, link classes and disabled links are kept");
    check(custom.style(custom.node("p-link-more-underline")).background == Color{0, .5f, 0, 1} &&
              custom.style(custom.node("p-link-more").children[0]).color == Color{0, .5f, 0, 1},
          "The underline follows the link props' color");
    // A disabled link and its underline dim when the link props give no color.
    Fixture dimmed({ui::RichLink{"more", "More", "open.guide", true}}, {.node = {.id = "p"}});
    const auto disabled = std::get<Color>(default_token_value(WidgetToken::text_disabled));
    check(dimmed.style(dimmed.node("p-link-more-underline")).background == disabled &&
              dimmed.style(dimmed.node("p-link-more").children[0]).color == disabled,
          "A disabled link and its underline read text_disabled");
}

void breaking() {
    // Japanese breaks between characters, never before closing punctuation or small kana, never after opening
    // punctuation.
    Fixture japanese({ui::RichSpan{"\xe3\x80\x8c\xe5\xbc\x95\xe7\x94\xa8\xe3\x80\x8d\xe3\x81\xa7\xe3\x81\x99\xe3"
                                   "\x80\x82\xe3\x81\xa1\xe3\x82\x87\xe3\x81\xa3\xe3\x81\xa8"}});
    // 「引 | 用」 | で | す。 | ちょっ | と: small kana stay with what precedes them.
    check(units(japanese.line()) == std::vector<std::string>{"\xe3\x80\x8c\xe5\xbc\x95", "\xe7\x94\xa8\xe3\x80\x8d",
                                                             "\xe3\x81\xa7", "\xe3\x81\x99\xe3\x80\x82",
                                                             "\xe3\x81\xa1\xe3\x82\x87\xe3\x81\xa3", "\xe3\x81\xa8"},
          "Japanese text breaks between characters under the kinsoku rules");
    // Hyphens allow a break after them; no-break spaces and opening brackets keep text together.
    Fixture latin({ui::RichSpan{"well-known (a b) x\xc2\xa0y"}});
    check(units(latin.line()) == std::vector<std::string>{"well-", "known ", "(a ", "b) ", "x\xc2\xa0y"},
          "Breaks follow hyphens and spaces but not no-break spaces");
    // Mixed Latin and Japanese break at the script boundary.
    Fixture mixed({ui::RichSpan{"USD\xe3\x82\x92\xe9\x96\x8b\xe3\x81\x8f"}});
    check(units(mixed.line()) == std::vector<std::string>{"USD", "\xe3\x82\x92", "\xe9\x96\x8b", "\xe3\x81\x8f"},
          "A break separates Latin from Japanese");

    // An inline element breaks like a Japanese character, but stays with following closing punctuation.
    Fixture element({ui::RichSpan{"Status "}, ui::Text("OK", {.id = "badge", .style = {.padding = Edges{0, 4, 0, 4}}}),
                     ui::RichSpan{"! then ("}, ui::Text("x", {.id = "icon"}), ui::RichSpan{")"}});
    check(units(element.line()) == std::vector<std::string>{"Status ", "OK|! ", "then ", "(|x|)"},
          "Inline elements flow as units and keep punctuation bound to them");

    // LF starts a line; an empty line keeps its height.
    Fixture hard({ui::RichSpan{"one\n\nthree "}, ui::Strong("four")});
    const auto& paragraph = hard.node("p");
    check(paragraph.children.size() == 3 && units(hard.line(1)) == std::vector<std::string>{"one"} &&
              units(hard.line(2)) == std::vector<std::string>{""} &&
              units(hard.line(3)) == std::vector<std::string>{"three ", "four"},
          "LF starts a new line Row and an empty line holds empty Text");
    check(near(hard.border("p-line-2").size.height, 20) &&
              near(hard.border("p-line-3").origin.y, hard.border("p-line-1").origin.y + 40),
          "Each hard line takes one line of height");
}

void wrapping() {
    // A 464-unit paragraph holds the whole sample on one 20-unit line.
    Fixture wide;
    check(near(wide.border("p").size.height, 20) && near(wide.border("p-line-1").size.width, 464),
          "A wide paragraph keeps its text on one line");
    // 120 units hold 15 placeholder scalars: units wrap as words, in order, from the left edge.
    Fixture narrow(sample(), {.node = {.id = "p"}}, {136, 200});
    const auto& line = narrow.line();
    std::vector<Rect> boxes;
    for (const auto& child : line.children) boxes.push_back(narrow.box(narrow.handle(child)).border_box);
    check(boxes.size() == 8, "Every unit has a box");
    // At 8 units per scalar, "Press Enter to " fills the 120 units exactly; then "apply, or read ", "the " and
    // "editing guide." each take a line.
    const std::array<float, 8> rows{8, 8, 8, 28, 28, 28, 48, 68};
    for (std::size_t i = 0; i < boxes.size(); ++i)
        check(near(boxes[i].origin.y, rows[i]) && right(boxes[i]) <= 128.001f,
              "Units wrap at word boundaries and stay inside the paragraph");
    check(near(boxes[0].origin.x, 8) && near(boxes[3].origin.x, 8) && near(boxes[6].origin.x, 8) &&
              near(boxes[7].origin.x, 8) && near(boxes[1].origin.x, right(boxes[0])),
          "Each line starts at the paragraph's left edge and units abut");
    check(near(narrow.border("p").size.height, 80), "The paragraph grows by its wrapped lines");
    const auto link = narrow.border("p-link-guide");
    const auto underline = narrow.border("p-link-guide-underline");
    check(near(underline.origin.x, link.origin.x) && near(underline.size.width, link.size.width) &&
              near(underline.size.height, 1) && near(right(underline), right(link)) &&
              near(underline.origin.y + 1, link.origin.y + link.size.height - 2),
          "The underline spans the link 2 units above its bottom");
    // A word wider than the paragraph overflows on its own line.
    Fixture overflow({ui::RichSpan{"a extraordinarily b"}}, {.node = {.id = "p"}}, {96, 200});
    check(units(overflow.line()) == std::vector<std::string>{"a ", "extraordinarily ", "b"} &&
              near(overflow.border("p").size.height, 60),
          "An oversized word keeps its own line");
}

// Text of every size in a line stands on one baseline, also where the line wraps and inside one unit.
void baselines() {
    const StyleDeclarations large{.text = {.size = 32.f}}, small{.text = {.size = 8.f}};
    Fixture f({ui::RichSpan{"one "}, ui::RichSpan{"Two", large}, ui::RichSpan{"! "}, ui::RichSpan{"three ", small},
               ui::RichLink{"guide", "guide", "open.guide"},
               ui::Row({ui::Text("new")}, {.id = "badge", .style = {.padding = Edges{5, 6, 3, 6}}}),
               ui::Box({}, {.id = "dot", .style = {.width = Dimension::points(6), .height = Dimension::points(6)}}),
               ui::Box({}, {.id = "low",
                            .style = {.align_self = AlignSelf::baseline,
                                      .width = Dimension::points(6),
                                      .height = Dimension::points(6)}})});
    const auto& line = f.line();
    check(units(line) == std::vector<std::string>{"one ", "Two|! ", "three ", "[guide]", "*", "*", "*"},
          "Mixed sizes keep their units");
    // The baseline of a Text with a line of 1.25 em whose 0.8 em ascent is centered.
    const auto baseline = [&](const UiNode& text) {
        const float size = f.style(text).text.size;
        return f.box(f.handle(text)).border_box.origin.y + size * (.125f + .8f);
    };
    // The 32-unit word gives the line its height and its baseline.
    const float shared = 8 + 32 * .925f;
    check(near(f.border("p").size.height, 40), "The largest text gives the line its height");
    for (const auto* text : {&line.children[0], &line.children[1].children[0], &line.children[1].children[1],
                             &line.children[2], &f.node("p-link-guide").children[0], &f.node("badge").children[0]})
        check(near(baseline(*text), shared), "Text leaves the line's baseline: " + text_of(*text));
    check(near(f.center("dot").y, 28), "An element without text is centered on its line");
    check(near(f.border("low").origin.y + 6, shared), "An element keeps the alignment it chooses");

    // A wrapped line has a baseline of its own, and one size alone keeps its 20-unit line.
    Fixture wrapped({ui::RichSpan{"small "}, ui::RichSpan{"Large ", large}, ui::RichSpan{"plain text "}},
                    {.node = {.id = "p"}}, {160, 200});
    const auto top = [&](std::size_t n) { return wrapped.box(wrapped.handle(wrapped.line().children[n])).border_box; };
    check(near(top(0).origin.y, 8 + 32 * .925f - 16 * .925f) && near(top(2).origin.y, 48) &&
              near(top(3).origin.y, 48) && near(wrapped.border("p").size.height, 60),
          "Each wrapped line aligns its own text");
}

void diagnostics() {
    ui::Session session;
    const auto lowered = [&](std::vector<ui::RichContent> content, ui::RichTextProps props = {.node = {.id = "p"}}) {
        return session.lower(ui::Column({ui::RichText(std::move(content), std::move(props))}), actions).diagnostics;
    };
    check(has(lowered(sample(), {}), "rich_text_id", "/root/children/0"), "The paragraph requires an ID");
    check(has(lowered({}), "rich_text_content", "/root/children/0"), "The paragraph requires content");
    check(has(lowered({ui::RichLink{"a", "One", "open.guide"}, ui::RichLink{"a", "Two", "open.guide"}}),
              "rich_link_keys", "/root/children/0") &&
              has(lowered({ui::RichLink{"", "One", "open.guide"}}), "rich_link_keys", "/root/children/0"),
          "Link keys are unique and nonempty");
    check(has(lowered({ui::RichLink{"a", "", "open.guide"}}), "rich_link_text", "/root/children/0") &&
              has(lowered({ui::RichLink{"a", "two\nlines", "open.guide"}}), "rich_link_text", "/root/children/0"),
          "Link text is nonempty and on one line");
    check(has(lowered({ui::RichLink{"a", "One", ""}}), "rich_link_action", "/root/children/0"),
          "A link needs an action");
    check(has(lowered(sample(), {.node = {.id = "p"}, .link = {.id = "l"}}), "rich_text_link_id", "/root/children/0"),
          "Link IDs are generated");
    check(has(lowered({ui::RichLink{"a", "One", "missing"}}), "unknown_action",
              "/root/children/0/children/0/children/0/events/activate"),
          "Link actions are registered like any other");
    check(lowered(sample()).empty(), "A valid paragraph lowers without diagnostics");
}

void semantics() {
    Fixture f;
    const auto projected = build_semantic_tree(f.semantic());
    check(projected.value && projected.diagnostics.empty(), "A paragraph with text projects without warnings");
    const auto& nodes = projected.value->nodes;
    const auto paragraph =
        std::find_if(nodes.begin(), nodes.end(), [](const SemanticNode& node) { return node.id == "p"; });
    check(paragraph != nodes.end() && paragraph->role == SemanticRole::paragraph &&
              paragraph->name == "Press Enter to apply, or read the editing guide." &&
              paragraph->name_source == NameSource::content && !paragraph->focusable && paragraph->actions.empty(),
          "The paragraph is named by all of its text, joined without separators");
    const auto index = static_cast<std::uint32_t>(paragraph - nodes.begin());
    std::vector<const SemanticNode*> under;
    for (const auto& node : nodes)
        if (node.parent == index) under.push_back(&node);
    check(under.size() == 1 && under[0]->id == "p-link-guide" && under[0]->role == SemanticRole::link &&
              under[0]->name == "editing guide" && under[0]->focusable && under[0]->actions.size() == 1 &&
              under[0]->actions[0].binding == "activate" && under[0]->actions[0].action == "open.guide",
          "Its only entry is the link, a focusable named link with its action; text has no entries");
    check(std::none_of(nodes.begin(), nodes.end(),
                       [](const SemanticNode& node) { return node.role == SemanticRole::text; }),
          "Paragraph text has no text entries");

    const auto captured = take(capture_semantics(f.semantic(), 4));
    const auto saved = take(save_semantics(captured));
    check(saved.find("\"role\":\"paragraph\"") != std::string::npos &&
              saved.find("\"role\":\"link\"") != std::string::npos && take(load_semantics(saved)) == captured,
          "The roles round trip in Semantic JSON");

    const auto inspection = take(capture_inspection({f.tree.get(), f.styles, &f.layout}));
    check(take(resolve_target(inspection, SemanticTarget{SemanticRole::link, "editing guide"})) ==
              *f.tree->find("p-link-guide"),
          "A link semantic target resolves");
    const auto request = take(request_semantic_action(f.semantic(), *f.tree->find("p-link-guide"), "activate"));
    check(request.action == "open.guide", "Activating a link requests its action");

    // A disabled link keeps its entry, without its action or a focus stop.
    auto content = sample();
    std::get<ui::RichLink>(content[3]).disabled = true;
    Fixture disabled(std::move(content));
    const auto later = take(capture_semantics(disabled.semantic(), 5));
    const auto entry = std::find_if(later.nodes.begin(), later.nodes.end(),
                                    [](const SemanticRecord& node) { return node.id == "p-link-guide"; });
    check(entry != later.nodes.end() && !entry->enabled && entry->actions.empty() && !entry->focusable,
          "A disabled link has no action or focus");
    const auto diff = take(diff_semantics(captured, later));
    check(diff.find("p-link-guide", SemanticChangeKind::action_removed) &&
              diff.find("p-link-guide", SemanticChangeKind::enabled_changed),
          "Disabling a link shows in a semantic diff");

    // Inline element text joins the paragraph's name; an inline button keeps its own entry.
    Fixture inline_button({ui::RichSpan{"Use "}, ui::Button("Reset", "show.items", {.node = {.id = "reset"}}),
                           ui::RichSpan{" to start over."}});
    const auto inline_nodes = take(build_semantic_tree(inline_button.semantic())).nodes;
    const auto button = std::find_if(inline_nodes.begin(), inline_nodes.end(),
                                     [](const SemanticNode& node) { return node.id == "reset"; });
    check(inline_nodes[button->parent].role == SemanticRole::paragraph &&
              inline_nodes[button->parent].name == "Use Reset to start over." && button->name == "Reset",
          "An inline button is an entry under the paragraph, whose name includes its text");

    check(take(load_document(take(save_document(f.authored.document, actions)), actions)) == f.authored.document,
          "A RichText document round trips");
}

void document_vocabulary() {
    const auto validate_root = [](UiNode child) {
        UiDocument document;
        document.root.children.push_back(std::move(child));
        return validate(document, ValidationContext{{"open"}});
    };
    UiNode paragraph;
    paragraph.properties["collection_role"] = std::string("paragraph");
    UiNode text;
    text.kind = NodeKind::text;
    text.properties["text"] = std::string("See ");
    UiNode link;
    link.properties["collection_role"] = std::string("link");
    link.events["activate"] = "open";
    UiNode label = text;
    label.properties["text"] = std::string("docs");
    link.children.push_back(label);
    paragraph.children.push_back(text);
    paragraph.children.push_back(link);
    check(validate_root(paragraph).empty(), "A paragraph holding Text and a link validates");

    auto bound = paragraph;
    bound.events["activate"] = "open";
    check(has(validate_root(bound), "collection_action", "/root/children/0/events/activate"),
          "A binding on the paragraph rejects");
    auto inert = paragraph;
    inert.children[1].events.clear();
    check(has(validate_root(inert), "link_action", "/root/children/0/children/1/events/activate"),
          "A link without an action rejects");
    auto nested = paragraph;
    UiNode control;
    control.events["activate"] = "open";
    nested.children[1].children.push_back(control);
    check(has(validate_root(nested), "link_child", "/root/children/0/children/1/children/1"),
          "A control inside a link rejects");

    UiDocument document;
    document.root.children.push_back(paragraph);
    const auto saved = take(save_document(document, ValidationContext{{"open"}}));
    check(saved.find("\"collection_role\":\"paragraph\"") != std::string::npos &&
              saved.find("\"collection_role\":\"link\"") != std::string::npos,
          "The roles encode as strings");
    check(take(load_document(saved, ValidationContext{{"open"}})) == document, "The roles round trip");
}

// The CPU reference backend paints the underline, and presses on the link, its text or its underline reach it.
void cpu_frame() {
    Fixture f;
    auto list = take(build_paint_list({f.tree.get(), f.styles, &f.layout, &f.text}));
    const auto glyphs = std::count_if(list.commands.begin(), list.commands.end(), [](const DrawCommand& command) {
        return std::holds_alternative<DrawGlyphRun>(command);
    });
    check(glyphs == 10, "Every Text paints its glyphs");
    std::erase_if(list.commands,
                  [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
    std::vector<std::uint8_t> target(480 * 160 * 4);
    CpuRenderer renderer;
    renderer.set_target({{480, 160}, target});
    check(renderer.submit({1, {480, 160}, 1}, list).empty(), "The frame submits");
    const auto pixel = [&](Point at) {
        const auto index = (std::size_t(at.y) * 480 + std::size_t(at.x)) * 4;
        return std::array<std::uint8_t, 4>{target[index], target[index + 1], target[index + 2], target[index + 3]};
    };
    const auto underline = f.border("p-link-guide-underline");
    const auto under = pixel({underline.origin.x + 4, underline.origin.y});
    const auto above = pixel({underline.origin.x + 4, underline.origin.y - 2});
    check(under[2] > under[0] && under[0] < 100 && above == std::array<std::uint8_t, 4>{255, 255, 255, 255},
          "The underline paints a blue line under the link");

    // Hits land on the deepest node; activation then routes from the link's Text to the link.
    const HitTestInput input{f.tree.get(), f.styles, &f.layout};
    const auto& link = f.node("p-link-guide");
    for (const Point at : {f.center("p-link-guide"), Point{underline.origin.x + 4, underline.origin.y}}) {
        const auto hit = take(hit_test(input, at));
        check(hit.target && (f.tree->get(*hit.target) == &link || f.tree->get(*hit.target) == &link.children[0]),
              "Presses on the link text and its underline hit the link's Text, not the underline");
    }
    const auto plain = take(hit_test(input, f.center("p-line-1")));
    check(plain.target && f.tree->get(*plain.target)->id != "p-link-guide", "Plain text does not hit the link");
}
} // namespace

int main() {
    try {
        composition();
        breaking();
        wrapping();
        baselines();
        diagnostics();
        semantics();
        document_vocabulary();
        cpu_frame();
        std::cout << "RichText composition, line breaking, wrapping, diagnostics, semantics, document vocabulary and "
                     "CPU frame checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
