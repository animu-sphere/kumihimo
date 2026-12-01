#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/text_pointer.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include "../check.hpp"
#include <algorithm>
#include <iostream>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;
using namespace std::chrono_literals;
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
const ValidationContext actions{{"before", "texture.edit", "texture.browse", "after"}};
struct Fixture {
    ui::Session session;
    Signal<TextEditState> path = session.state("path", take(make_text_edit_state(1, "")));
    Signal<bool> disabled = session.state("disabled", false);
    std::string status;
    ui::Presentation authored;
    UiDocument document;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    Size viewport{360, 240};
    ui::Element form() const {
        return ui::Column({ui::Button("Before", "before", {.node = {.id = "before"}}),
                           ui::FilePathInput("Texture", path, {.edit = "texture.edit", .browse = "texture.browse"},
                                             {.node = {.id = "texture", .style = {.width = Dimension::points(300)}},
                                              .disabled = disabled,
                                              .placeholder = "No file",
                                              .status = status}),
                           ui::Button("After", "after", {.node = {.id = "after"}})},
                          {.id = "root", .style = {.align = Align::start, .text = {.size = 20.f}}});
    }
    void build() {
        authored = take(session.lower(form(), actions));
        document = authored.document;
        tree = take(UiTree::create(document, actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles}));
        layout = take(compute_layout({tree.get(), styles, viewport, &text, {}}));
    }
    void write(TextEditState next) {
        session.update([&] { path.write(std::move(next)); });
        build();
    }
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    SemanticInput semantic(std::optional<NodeHandle> focused = {}) const {
        return {tree.get(), styles, &layout, focused};
    }
    NodeHandle node(std::string_view id) const { return *tree->find(id); }
    const LayoutBox& box(std::string_view id) const {
        const auto target = node(id);
        return *std::find_if(layout.boxes.begin(), layout.boxes.end(),
                             [&](const LayoutBox& box) { return box.node == target; });
    }
    bool shown(std::string_view id) const { return styles[node(id).index].display != Display::none; }
};
const SemanticNode& entry(const SemanticTree& tree, std::string_view id) {
    const auto at =
        std::find_if(tree.nodes.begin(), tree.nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
    check(at != tree.nodes.end(), "Missing file path semantic entry");
    return *at;
}
const UiNode* search(const UiNode& node, std::string_view id) {
    if (node.id == id) return &node;
    for (const auto& child : node.children)
        if (const auto* found = search(child, id)) return found;
    return nullptr;
}
const UiNode& find(const UiNode& node, std::string_view id) {
    const auto* found = search(node, id);
    check(found != nullptr, "Missing authored node");
    return *found;
}
Property text(const char* value) { return Property{std::string(value)}; }
const std::string browse_label = "Browse\xe2\x80\xa6";

void composition() {
    Fixture f;
    f.build();
    const auto& owner = find(f.document.root, "texture");
    check(owner.properties.at("collection_role") == text("group") &&
              owner.properties.at("labelled_by") == Property{NodeReference{"texture-label"}} && owner.events.empty() &&
              owner.children.size() == 2 && owner.children[0].id == "texture-label" &&
              owner.children[1].id == "texture-row" && owner.children[1].children.size() == 2 &&
              owner.children[1].children[0].id == "texture-path" &&
              owner.children[1].children[1].id == "texture-browse",
          "FilePathInput must lower to a labelled group holding the label and a row of path and browse parts");
    const auto& field = find(f.document.root, "texture-path");
    check(field.properties.at("edit_role") == text("text_input") && field.properties.at("edit_value") == text("") &&
              field.properties.at("labelled_by") == Property{NodeReference{"texture-label"}} &&
              field.events.at("activate") == "texture.edit" && field.children.size() == 2 &&
              field.children[0].id == "texture-path-value" && field.children[1].id == "texture-placeholder" &&
              field.children[1].properties.at("text") == text("No file"),
          "The path field is a text_input named by the group's label, with value and placeholder Texts");
    const auto& browse = find(f.document.root, "texture-browse");
    check(browse.events.at("activate") == "texture.browse" && browse.children.size() == 1 &&
              browse.children[0].properties.at("text") == Property{browse_label},
          "The browse part is an ordinary Button requesting the browse command");
    check(validate_sources(f.authored.document, f.authored.sources).empty(), "Generated parts need valid sources");
    check(!f.shown("texture-label") && f.shown("texture-placeholder"),
          "The label takes no space and an empty path shows the placeholder");
    const auto row = f.box("texture-row").border_box;
    const auto path = f.box("texture-path").border_box;
    const auto button = f.box("texture-browse").border_box;
    check(f.box("texture").border_box.size.width == 300 && row.size.width == 300 &&
              path.size.width + 4 + button.size.width == 300 && button.origin.x == path.origin.x + path.size.width + 4,
          "The path field takes the row's remaining width before the browse button");

    f.write(take(make_text_edit_state(1, "C:/assets/brick.png")));
    check(find(f.document.root, "texture-path").properties.at("edit_value") == text("C:/assets/brick.png") &&
              find(f.document.root, "texture-path-value").properties.at("text") == text("C:/assets/brick.png") &&
              !f.shown("texture-placeholder") && f.box("texture-browse").border_box.size.width == button.size.width,
          "A path hides the placeholder and keeps the browse button's width");
    const auto long_path = take(make_text_edit_state(1, std::string(200, 'x') + ".png"));
    f.write(long_path);
    check(f.box("texture-row").border_box.size.width == 300 &&
              f.box("texture-browse").border_box.size.width == button.size.width,
          "A long path clips inside the field instead of pushing the browse button out");

    auto composing = take(make_text_edit_state(1, ""));
    composing = take(edit_text(composing, {1, composing.revision, TextCompositionStart{}}));
    composing =
        take(edit_text(composing, {1, composing.revision, TextCompositionUpdate{composing.composition->id, "に", 3}}));
    f.write(composing);
    check(find(f.document.root, "texture-path").properties.at("edit_value") == text("に") &&
              !f.shown("texture-placeholder"),
          "An open composition presents its preedit as the path");

    f.status = "File not found";
    f.build();
    const auto& status = find(f.document.root, "texture-status");
    check(f.document.root.children[1].children.size() == 3 && status.properties.at("text") == text("File not found") &&
              f.box("texture-status").border_box.origin.y >=
                  f.box("texture-row").border_box.origin.y + f.box("texture-row").border_box.size.height,
          "A nonempty status composes the <id>-status Text below the row");

    ui::Session literal;
    const auto plain = take(literal.lower(
        ui::FilePathInput("Output", take(make_text_edit_state(2, "out.usda")),
                          {.edit = "texture.edit", .browse = "texture.browse"},
                          {.node = {.id = "plain"}, .browse_label = "Choose", .part_classes = {"control"}}),
        actions));
    check(find(plain.document.root, "plain-path").children.size() == 1 &&
              find(plain.document.root, "plain-browse").children[0].properties.at("text") == text("Choose") &&
              !search(plain.document.root, "plain-status") &&
              find(plain.document.root, "plain-path").classes == std::vector<std::string>{"control"} &&
              find(plain.document.root, "plain-browse").classes == std::vector<std::string>{"control"} &&
              find(plain.document.root, "plain").classes.empty(),
          "Without a placeholder or status the field holds only the value; label and part classes are configurable");
}

void semantics() {
    Fixture f;
    f.write(take(make_text_edit_state(1, "brick.png")));
    const auto tree = take(build_semantic_tree(f.semantic()));
    const auto& group = entry(tree, "texture");
    check(group.role == SemanticRole::group && group.name == "Texture" &&
              group.name_source == NameSource::relationship && group.actions.empty() && !group.focusable &&
              !group.value,
          "The FilePathInput projects a group named by its label");
    const auto& field = entry(tree, "texture-path");
    check(field.role == SemanticRole::text_input && field.name == "Texture" && field.value == "brick.png" &&
              field.focusable && tree.nodes[field.parent].id == "texture" &&
              field.actions == std::vector<SemanticAction>{{"activate", "texture.edit"}},
          "The path field projects a text_input named by the label with its presented path");
    const auto& browse = entry(tree, "texture-browse");
    check(browse.role == SemanticRole::button && browse.name == browse_label && browse.focusable &&
              tree.nodes[browse.parent].id == "texture" &&
              browse.actions == std::vector<SemanticAction>{{"activate", "texture.browse"}},
          "The browse part projects a button inside the group");
    check(take(request_semantic_action(f.semantic(), f.node("texture-browse"), "activate")).action == "texture.browse",
          "An agent can request browsing without a pointer");

    std::chrono::microseconds time{0};
    FocusDispatcher focus;
    (void)take(focus.focus(f.hit(), f.node("before")));
    check(take(focus.dispatch(f.hit(), {++time, FocusNext{}})).focused == f.node("texture-path") &&
              take(focus.dispatch(f.hit(), {++time, FocusNext{}})).focused == f.node("texture-browse") &&
              take(focus.dispatch(f.hit(), {++time, FocusNext{}})).focused == f.node("after"),
          "The path field and the browse button are separate Tab stops");

    const auto center = [&](std::string_view id) {
        const auto rect = f.box(id).border_box;
        return Point{rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
    };
    check(take(text_pointer_target(f.hit(), center("texture-path"))) == f.node("texture-path") &&
              !take(text_pointer_target(f.hit(), center("texture-browse"))),
          "The field places the caret; the browse button keeps its own press meaning");

    f.session.update([&] { f.disabled.write(true); });
    f.build();
    const auto disabled_tree = take(build_semantic_tree(f.semantic()));
    const auto& disabled_field = entry(disabled_tree, "texture-path");
    const auto& disabled_browse = entry(disabled_tree, "texture-browse");
    check(!entry(disabled_tree, "texture").enabled && !disabled_field.enabled && !disabled_field.focusable &&
              disabled_field.actions.empty() && disabled_field.value == "brick.png" && !disabled_browse.enabled &&
              disabled_browse.actions.empty(),
          "A disabled FilePathInput keeps its path observable without actions or focus");
}

void dialog() {
    using ui::FileDialogMode;
    const ui::FileDialogOptions images{
        FileDialogMode::open_file, "Choose texture", {{"Images", {"png", "JPG"}}, {"All files", {}}}};
    check(ui::check_file_dialog_options(images).empty() && ui::check_file_dialog_options({}).empty() &&
              ui::check_file_dialog_options({FileDialogMode::choose_folder}).empty(),
          "Labelled filters with plain extensions and filterless folder choosers are valid");
    const auto invalid = ui::check_file_dialog_options(
        {FileDialogMode::open_file, "", {{"", {"png"}}, {"Bad", {"", ".png", "a/b", "*", "t\x01"}}}});
    check(has(invalid, "file_dialog_filter", "/filters/0/label") &&
              has(invalid, "file_dialog_extension", "/filters/1/extensions/0") &&
              has(invalid, "file_dialog_extension", "/filters/1/extensions/1") &&
              has(invalid, "file_dialog_extension", "/filters/1/extensions/2") &&
              has(invalid, "file_dialog_extension", "/filters/1/extensions/3") &&
              has(invalid, "file_dialog_extension", "/filters/1/extensions/4") && invalid.size() == 6,
          "Unlabelled filters and extensions with dots, separators, wildcards or controls are rejected");
    check(has(ui::check_file_dialog_options({FileDialogMode::choose_folder, "", {{"Images", {"png"}}}}),
              "file_dialog_folder_filters", "/filters"),
          "A folder chooser takes no filters");

    auto path = take(make_text_edit_state(7, "old.png"));
    path = take(edit_text(path, {7, path.revision, TextEditSelection{0, 3}}));
    const auto request = ui::file_dialog_request(path, images);
    check(request.options == images && request.initial_path == "old.png" && request.owner == 7 &&
              request.revision == path.revision,
          "A request records the options, the committed path and the path state it was made against");
    const auto chosen = take(ui::apply_file_dialog_choice(path, request, "C:\\textures\\\xe3\x83\xac\xe3\x83\xb3.png"));
    check(chosen.owner == 7 && chosen.revision == path.revision + 1 &&
              chosen.text == "C:\\textures\\\xe3\x83\xac\xe3\x83\xb3.png" && chosen.anchor == chosen.text.size() &&
              chosen.caret == chosen.text.size() && !chosen.composition && chosen.lines == TextLines::single &&
              validate(chosen).empty(),
          "A choice replaces the path under a new revision with the caret at its end");

    auto edited = take(edit_text(path, {7, path.revision, TextEditInsert{"new"}}));
    check(has(ui::apply_file_dialog_choice(edited, request, "x.png").diagnostics, "file_dialog_stale", "/path"),
          "A completion after an edit is stale");
    auto composing = take(edit_text(path, {7, path.revision, TextCompositionStart{}}));
    auto composing_request = ui::file_dialog_request(composing, images);
    check(has(ui::apply_file_dialog_choice(composing, composing_request, "x.png").diagnostics, "file_dialog_stale",
              "/path"),
          "A completion while a composition is open is stale");
    auto other = path;
    other.owner = 8;
    check(has(ui::apply_file_dialog_choice(other, request, "x.png").diagnostics, "file_dialog_stale", "/path"),
          "A completion for another owner is stale");
    check(has(ui::apply_file_dialog_choice(path, request, std::string("a\0b", 3)).diagnostics, "file_dialog_nul",
              "/chosen"),
          "A chosen path with an embedded NUL is rejected");
    for (const auto& [bad, code] :
         {std::pair{std::string("a\nb"), "multiline_text"}, std::pair{std::string("\xff"), "invalid_utf8"},
          std::pair{std::string(max_text_edit_bytes + 1, 'a'), "text_too_long"}}) {
        const auto rejected = ui::apply_file_dialog_choice(path, request, bad);
        check(!rejected && rejected.diagnostics.size() == 1 && rejected.diagnostics.front().code == code,
              "A choice the single-line editor rejects reports the editor's diagnostic");
    }
}

void file_types() {
    const std::vector<ui::FileTypeFilter> images{{"Images", {"png", "jpg"}}};
    check(ui::file_type_accepts({}, "anything") && ui::file_type_accepts(images, "a.png") &&
              ui::file_type_accepts(images, "C:\\x\\B.PNG") && ui::file_type_accepts(images, "dir.v2/photo.Jpg") &&
              ui::file_type_accepts(images, ".png"),
          "Extensions after the last dot of the last component match ASCII case-insensitively");
    check(!ui::file_type_accepts(images, "a.png.bak") && !ui::file_type_accepts(images, "png") &&
              !ui::file_type_accepts(images, "dir.png/readme") && !ui::file_type_accepts(images, "dir.png\\readme") &&
              !ui::file_type_accepts(images, "a.") && !ui::file_type_accepts(images, ""),
          "Other extensions, extensionless names and dotted folders do not match");
    const std::vector<ui::FileTypeFilter> any{{"Images", {"png"}}, {"All files", {}}};
    check(ui::file_type_accepts(any, "notes.txt") && ui::file_type_accepts(any, ""),
          "A filter without extensions accepts every path");
}

void rejection() {
    ui::Session session;
    const auto lower = [&](ui::Element element) { return session.lower(ui::Column({std::move(element)}), actions); };
    const ui::FilePathInputActions commands{.edit = "texture.edit", .browse = "texture.browse"};
    const auto single = take(make_text_edit_state(2, "a.png"));
    check(has(lower(ui::FilePathInput("Texture", single, commands)).diagnostics, "file_path_input_id",
              "/root/children/0"),
          "FilePathInput requires a stable ID");
    const auto multiple = take(make_text_edit_state(1, "a\nb", TextLines::multiple));
    check(has(lower(ui::FilePathInput("Texture", multiple, commands, {.node = {.id = "texture"}})).diagnostics,
              "edit_lines", "/root/children/0/children/1/children/0/children/0/properties/text"),
          "FilePathInput rejects a multiple-line state at its value Text");
    const auto unknown =
        session.lower(ui::FilePathInput("Texture", single, {.edit = "texture.edit", .browse = "missing"},
                                        {.node = {.id = "texture"}}),
                      actions);
    check(!unknown && std::any_of(unknown.diagnostics.begin(), unknown.diagnostics.end(),
                                  [](const Diagnostic& error) { return error.code == "unknown_action"; }),
          "The browse command is validated like any Button action");
}
} // namespace

int main() {
    try {
        composition();
        semantics();
        dialog();
        file_types();
        rejection();
        std::cout << "FilePathInput composition, semantics, dialog request and file type checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
