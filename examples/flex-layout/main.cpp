#include <kumihimo/render/paint.hpp>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {
kumihimo::UiNode node(kumihimo::NodeKind kind, std::string id, std::vector<kumihimo::UiNode> children = {}) {
    kumihimo::UiNode result;
    result.kind = kind;
    result.id = std::move(id);
    result.children = std::move(children);
    return result;
}
kumihimo::UiNode label(std::string id, std::string text) {
    auto result = node(kumihimo::NodeKind::text, std::move(id));
    result.properties["text"] = std::move(text);
    return result;
}
}

int main() {
    // A centered menu panel: title above a row of two growing buttons.
    kumihimo::UiDocument document;
    document.root = node(kumihimo::NodeKind::box, "screen",
                         {node(kumihimo::NodeKind::box, "panel",
                               {
                                   label("title", "Kumihimo"),
                                   node(kumihimo::NodeKind::box, "buttons",
                                        {
                                            node(kumihimo::NodeKind::box, "start", {label("start-label", "Start")}),
                                            node(kumihimo::NodeKind::box, "quit", {label("quit-label", "Quit")}),
                                        }),
                               })});
    auto created = kumihimo::UiTree::create(document);
    if (!created) return 1;
    const auto& tree = **created.value;

    // Already-resolved styles, indexed by node handle; no stylesheet resolution exists yet.
    std::vector<kumihimo::ResolvedStyle> styles(tree.size());
    auto style = [&](const char* id) -> kumihimo::ResolvedStyle& { return styles[tree.find(id)->index]; };
    style("screen").justify = kumihimo::Justify::center;
    style("screen").align = kumihimo::Align::center;
    style("screen").background = {0.05f, 0.05f, 0.05f, 1};
    auto& panel = style("panel");
    panel.width = kumihimo::Dimension::points(240);
    panel.padding = {16, 16, 16, 16};
    panel.border = {2, 2, 2, 2};
    panel.gap = 12;
    panel.background = {0.15f, 0.15f, 0.15f, 1};
    panel.border_color = {0.4f, 0.4f, 0.4f, 1};
    panel.corner_radius = 8;
    style("buttons").direction = kumihimo::FlexDirection::row;
    style("buttons").gap = 8;
    for (const char* id : {"start", "quit"}) {
        style(id).grow = 1;
        style(id).padding = {8, 8, 8, 8};
        style(id).align = kumihimo::Align::center;
        style(id).background = {0.2f, 0.3f, 0.5f, 1};
    }

    kumihimo::PlaceholderTextShaper text;
    const auto result = kumihimo::compute_layout({&tree, styles, {640, 360}, &text});
    if (!result) return 2;
    for (const auto& box : result.value->boxes) {
        const auto& r = box.border_box;
        std::cout << *tree.get(box.node)->id << ": x=" << r.origin.x << " y=" << r.origin.y << " w=" << r.size.width
                  << " h=" << r.size.height << '\n';
    }
    std::cout << "Laid out " << result.value->boxes.size() << " boxes with placeholder text metrics.\n";
    const auto paint = kumihimo::build_paint_list({&tree, styles, &*result.value, &text});
    if (!paint || !kumihimo::validate(*paint.value).empty()) return 3;
    std::cout << "Generated " << paint.value->commands.size()
              << " backend-neutral paint commands with placeholder glyphs. No GPU rendering is performed.\n";
}
