#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/input/pointer.hpp>
#include <kumihimo/inspection/invariants.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include "../check.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>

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

const ValidationContext actions{{"content.open", "edit.undo", "toast.saved", "toast.failed"}};

std::vector<ui::Toast> sample() {
    return {{"saved", "Reset Cube's properties.", ui::ToastSeverity::success, "Undo", "edit.undo", "toast.saved"},
            {"failed", "Scale could not finish. Enter a number from 0 to 10.", ui::ToastSeverity::error, "", "",
             "toast.failed"}};
}

// A ToastStack over a full-size Button under a Column root, built through every stage up to semantics.
struct Fixture {
    ui::Session session;
    ui::Presentation authored;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    Size viewport;
    explicit Fixture(std::vector<ui::Toast> toasts = sample(), ui::ToastStackProps props = {.node = {.id = "toasts"}},
                     Size size = {480, 240}, const Theme* theme = nullptr, const StyleSheet& sheet = {})
        : viewport(size) {
        authored = take(session.lower(
            ui::Column(
                {ui::Button("Content", "content.open",
                            {.node = {.id = "content", .style = {.grow = 1.f, .background = Color{1, 1, 1, 1}}}}),
                 ui::ToastStack(std::move(toasts), std::move(props))},
                {.id = "root",
                 .style = {.align = Align::stretch,
                           .height = Dimension::points(size.height),
                           .background = Color{.9f, .9f, .9f, 1}}}),
            actions));
        tree = take(UiTree::create(authored.document, actions));
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles, theme, authored.defaults}));
        layout = take(compute_layout({tree.get(), styles, size, &text}));
    }
    const ResolvedStyle& style(std::string_view id) const { return styles[tree->find(id)->index]; }
    SemanticInput semantic() const { return {tree.get(), styles, &layout}; }
    const LayoutBox& box(std::string_view id) const {
        const auto target = *tree->find(id);
        return *std::find_if(layout.boxes.begin(), layout.boxes.end(),
                             [&](const LayoutBox& box) { return box.node == target; });
    }
    Rect border(std::string_view id) const { return box(id).border_box; }
    Point center(std::string_view id) const {
        const auto rect = border(id);
        return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
    }
};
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
bool near(float a, float b, float tolerance = 1e-3f) { return std::abs(a - b) < tolerance; }
float right(Rect rect) { return rect.origin.x + rect.size.width; }
float bottom(Rect rect) { return rect.origin.y + rect.size.height; }

// A Notice is a stack's card on its own: the same look, role, parts and buttons under its own ID, placed by its parent.
void notice() {
    const auto compose = [](ui::Element element) {
        ui::Session session;
        return take(session.lower(ui::Column({std::move(element)}, {.id = "root"}), actions));
    };
    ui::Toast toast{"saved",      "Reset Cube's properties.", ui::ToastSeverity::warning, "Undo", "edit.undo",
                    "toast.saved"};
    const auto stacked = compose(ui::ToastStack({toast}, {.node = {.id = "toasts"}}));
    const auto single = compose(ui::Notice(toast.message, {.node = {.id = "toasts-saved"},
                                                           .severity = toast.severity,
                                                           .action_label = toast.action_label,
                                                           .action = toast.action,
                                                           .dismiss_action = toast.dismiss_action}));
    check(find(single.document.root, "toasts-saved") == find(stacked.document.root, "toasts-saved"),
          "A Notice must be the card a ToastStack makes");

    const auto rejected = [](ui::Element element, const char* code) {
        ui::Session session;
        const auto result = session.lower(ui::Column({std::move(element)}, {.id = "root"}), actions);
        return !result && std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                                      [&](const Diagnostic& error) { return error.code == code; });
    };
    check(rejected(ui::Notice("Saved"), "notice_id") &&
              rejected(ui::Notice("", {.node = {.id = "n"}}), "toast_message") &&
              rejected(ui::Notice("Saved", {.node = {.id = "n"}, .action_label = "Undo"}), "toast_action") &&
              rejected(ui::Notice("Saved", {.node = {.id = "n"}, .severity = static_cast<ui::ToastSeverity>(9)}),
                       "toast_severity") &&
              rejected(ui::Notice("Saved", {.node = {.id = "n"}, .button = {.id = "b"}}), "toast_button_id"),
          "A Notice must report what it cannot show");
}

void durations() {
    check(ui::toast_duration(ui::ToastSeverity::info) == ui::toast_seconds &&
              ui::toast_duration(ui::ToastSeverity::success) == ui::toast_seconds && ui::toast_seconds == 5,
          "Info and success toasts last toast_seconds");
    check(!ui::toast_duration(ui::ToastSeverity::warning) && !ui::toast_duration(ui::ToastSeverity::error),
          "Warnings and errors stay until the host dismisses them");
}

void composition() {
    Fixture f;
    const auto& root = f.authored.document.root;
    const auto& saved = find(root, "toasts-saved");
    const auto& failed = find(root, "toasts-failed");
    check(saved.properties.at("live_region") == Property{std::string("status")} &&
              failed.properties.at("live_region") == Property{std::string("alert")} &&
              saved.properties.at("labelled_by") == Property{NodeReference{"toasts-saved-message"}} &&
              saved.events.empty() && failed.events.empty(),
          "Toasts are live regions by severity, named by their message and without bindings of their own");
    check(saved.children.size() == 2 && saved.children[0].id == "toasts-saved-mark" &&
              saved.children[1].id == "toasts-saved-body" && saved.children[1].children.size() == 3 &&
              saved.children[1].children[0].id == "toasts-saved-message" &&
              saved.children[1].children[1].id == "toasts-saved-action" &&
              saved.children[1].children[2].id == "toasts-saved-dismiss" && failed.children[1].children.size() == 2 &&
              !search(root, "toasts-failed-action"),
          "A toast holds its mark and a body with its message, action and Dismiss button");
    check(find(root, "toasts-saved-action").events.at("activate") == "edit.undo" &&
              find(root, "toasts-saved-dismiss").events.at("activate") == "toast.saved" &&
              find(root, "toasts-saved-dismiss").properties.at("labelled_by") ==
                  Property{NodeReference{"toasts-saved-dismiss-label"}},
          "The buttons request the host's commands and Dismiss is named by its hidden label");
    check(validate_sources(f.authored.document, f.authored.sources).empty(), "Generated parts need valid sources");

    // The stack sits inset from the root's bottom-right corner, toasts in order 8 units apart.
    const auto stack = f.border("toasts");
    check(near(right(stack), 480 - 16) && near(bottom(stack), 240 - 16) && near(stack.size.width, 320),
          "The stack is 320 units wide, 16 units from the right and bottom");
    const auto first = f.border("toasts-saved");
    const auto second = f.border("toasts-failed");
    check(near(first.origin.y, stack.origin.y) && near(second.origin.y, bottom(first) + 8) &&
              near(bottom(second), bottom(stack)) && near(first.size.width, 320) && near(second.size.width, 320),
          "Toasts fill the stack's width in order from top to bottom");
    check(near(f.border("content").size.height, 240), "The stack takes no space from ordinary content");
    const auto mark = f.border("toasts-saved-mark");
    check(near(mark.size.width, 4) && near(mark.origin.x, first.origin.x + 1) &&
              near(mark.size.height, first.size.height - 2),
          "The mark is a 4-unit strip along the toast's leading edge");
    const auto message = f.border("toasts-saved-message");
    const auto action = f.border("toasts-saved-action");
    const auto dismiss = f.border("toasts-saved-dismiss");
    check(right(message) <= action.origin.x && right(action) <= dismiss.origin.x && right(dismiss) <= right(first),
          "The message comes first, then the action and the Dismiss button inside the toast");

    // In a narrow stack the message wraps and the buttons stay inside the toast.
    Fixture narrow(sample(), {.node = {.id = "toasts"}, .width = 180}, {240, 240});
    const auto toast = narrow.border("toasts-saved");
    check(near(toast.size.width, 180) &&
              narrow.border("toasts-saved-message").size.height > f.border("toasts-saved-message").size.height + 1 &&
              right(narrow.border("toasts-saved-dismiss")) <= right(toast) + 1e-3f,
          "A narrow toast wraps its message and keeps its buttons");

    Fixture styled(sample(),
                   {.node = {.id = "toasts", .classes = {"notices"}}, .inset = 4, .button = {.classes = {"control"}}});
    check(near(right(styled.border("toasts")), 476) && near(bottom(styled.border("toasts")), 236) &&
              find(styled.authored.document.root, "toasts").classes == std::vector<std::string>{"notices"} &&
              find(styled.authored.document.root, "toasts-saved-action").classes ==
                  std::vector<std::string>{"control", "notices::action"},
          "Author classes, the inset and button classes before the action part's are kept");

    Fixture empty({});
    check(find(empty.authored.document.root, "toasts").children.empty() && empty.border("toasts").size.height == 0,
          "An empty stack has no toasts and no height");
}

void diagnostics() {
    ui::Session session;
    const auto lowered = [&](std::vector<ui::Toast> toasts, ui::ToastStackProps props = {.node = {.id = "t"}}) {
        return session.lower(ui::Column({ui::ToastStack(std::move(toasts), std::move(props))}), actions).diagnostics;
    };
    check(has(lowered(sample(), {}), "toast_stack_id", "/root/children/0"), "The stack requires an ID");
    check(has(lowered({{"a", "One"}, {"a", "Two"}}), "toast_keys", "/root/children/0") &&
              has(lowered({{"", "One"}}), "toast_keys", "/root/children/0"),
          "Toast keys are unique and nonempty");
    check(has(lowered({{"a", ""}}), "toast_message", "/root/children/0"), "A toast needs a message");
    check(
        has(lowered({{"a", "One", ui::ToastSeverity::info, "Undo"}}), "toast_action", "/root/children/0") &&
            has(lowered({{"a", "One", ui::ToastSeverity::info, "", "edit.undo"}}), "toast_action", "/root/children/0"),
        "An action needs both its text and its command");
    check(has(lowered({{"a", "One", static_cast<ui::ToastSeverity>(9)}}), "toast_severity", "/root/children/0"),
          "An unknown severity rejects");
    check(has(lowered(sample(), {.node = {.id = "t"}, .width = 0}), "toast_stack_geometry", "/root/children/0") &&
              has(lowered(sample(), {.node = {.id = "t"}, .inset = std::numeric_limits<float>::quiet_NaN()}),
                  "toast_stack_geometry", "/root/children/0"),
          "The width and inset must be usable");
    check(has(lowered(sample(), {.node = {.id = "t"}, .button = {.id = "b"}}), "toast_button_id", "/root/children/0"),
          "Button IDs are generated");
}

void semantics() {
    Fixture f;
    const auto projected = build_semantic_tree(f.semantic());
    check(projected.value && projected.diagnostics.empty(), "Named toasts project without warnings");
    const auto& nodes = projected.value->nodes;
    const auto entry = [&](std::string_view id) {
        const auto found =
            std::find_if(nodes.begin(), nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
        check(found != nodes.end(), "Missing semantic entry");
        return found;
    };
    const auto saved = entry("toasts-saved");
    const auto failed = entry("toasts-failed");
    check(saved->role == SemanticRole::status && saved->name == "Reset Cube's properties." &&
              saved->name_source == NameSource::relationship && !saved->focusable && saved->actions.empty() &&
              !saved->value,
          "A success toast is a named, unfocusable status without actions");
    check(failed->role == SemanticRole::alert && failed->name == "Scale could not finish. Enter a number from 0 to 10.",
          "An error toast is a named alert");
    const auto index = [&](auto it) { return static_cast<std::uint32_t>(it - nodes.begin()); };
    const auto action = entry("toasts-saved-action");
    const auto dismiss = entry("toasts-saved-dismiss");
    check(action->role == SemanticRole::button && action->name == "Undo" && action->parent == index(saved) &&
              action->focusable && action->actions.size() == 1 && action->actions[0].action == "edit.undo",
          "The action is a focusable button inside its toast");
    check(dismiss->role == SemanticRole::button && dismiss->name == "Dismiss" &&
              dismiss->name_source == NameSource::relationship && dismiss->parent == index(saved) &&
              dismiss->actions[0].action == "toast.saved" && entry("toasts-failed-dismiss")->parent == index(failed),
          "Dismiss is a button named Dismiss inside its toast");
    check(std::none_of(nodes.begin(), nodes.end(),
                       [](const SemanticNode& node) {
                           return node.id && (node.id->ends_with("-message") || node.id->ends_with("-mark") ||
                                              node.id->ends_with("-body") || *node.id == "toasts");
                       }),
          "The stack, marks, bodies and messages are presentational");
    const auto request = take(request_semantic_action(f.semantic(), *f.tree->find("toasts-saved-action"), "activate"));
    check(request.action == "edit.undo", "The action button requests its command");

    const auto captured = take(capture_semantics(f.semantic(), 4));
    const auto saved_json = take(save_semantics(captured));
    check(saved_json.find("\"role\":\"status\"") != std::string::npos &&
              saved_json.find("\"role\":\"alert\"") != std::string::npos &&
              take(load_semantics(saved_json)) == captured,
          "Both roles round trip in Semantic JSON");

    const auto inspection = take(capture_inspection({f.tree.get(), f.styles, &f.layout}));
    check(take(resolve_target(inspection, SemanticTarget{SemanticRole::alert, failed->name})) ==
                  *f.tree->find("toasts-failed") &&
              take(resolve_target(inspection, SemanticTarget{SemanticRole::status, saved->name})) ==
                  *f.tree->find("toasts-saved"),
          "Status and alert semantic targets resolve");

    // The lowered document is ordinary UI JSON v1.
    check(take(load_document(take(save_document(f.authored.document, actions)), actions)) == f.authored.document,
          "A ToastStack's document round trips");
}

void document_vocabulary() {
    const auto validate_root = [](UiNode child) {
        UiDocument document;
        document.root.children.push_back(std::move(child));
        return validate(document, ValidationContext{{"dismiss", "open"}});
    };
    const auto region = [](std::string kind) {
        UiNode node;
        node.id = "notice";
        node.properties["live_region"] = std::move(kind);
        return node;
    };
    const auto location = "/root/children/0/properties/live_region";
    check(validate_root(region("status")).empty() && validate_root(region("alert")).empty(),
          "Status and alert live regions validate");
    check(has(validate_root(region("log")), "live_region", location), "Other live region kinds reject");
    for (const auto* marker : {"separator", "scrollbar", "focusable", "modal", "progress_bar"}) {
        auto marked = region("status");
        marked.properties[marker] = true;
        check(has(validate_root(marked), "live_region", location), "Another role marker or focus rejects");
    }
    auto toggle = region("status");
    toggle.properties["toggle_role"] = std::string("checkbox");
    check(has(validate_root(toggle), "live_region", location), "A toggle role rejects");
    auto collection = region("status");
    collection.properties["collection_role"] = std::string("toolbar");
    check(has(validate_root(collection), "live_region", location), "A collection role rejects");
    auto bound = region("alert");
    bound.events["activate"] = "open";
    check(has(validate_root(bound), "live_region", location), "A binding on the region rejects");
    auto controls = region("alert");
    UiNode button;
    button.events["activate"] = "dismiss";
    controls.children.push_back(std::move(button));
    check(validate_root(controls).empty(), "Controls inside a live region validate");
    UiNode text;
    text.kind = NodeKind::text;
    text.properties["text"] = std::string("x");
    text.properties["live_region"] = std::string("status");
    check(has(validate_root(text), "unknown_property", location), "Text nodes cannot be live regions");

    UiDocument document;
    document.root.children.push_back(region("alert"));
    const auto saved = take(save_document(document));
    check(saved.find("\"live_region\":\"alert\"") != std::string::npos, "The property encodes as a JSON string");
    check(take(load_document(saved)) == document, "The property round trips");
}

// The CPU reference backend paints the toasts above earlier content, and hit testing agrees.
// The toasts' widget looks read the tokens: a theme switch restyles the card and its buttons without moving them,
// the buttons show hover, press and focus without moving their labels, and theme and sheet rules, including rules
// for the parts, replace the looks while button styles still come last.
void look() {
    const auto color = [](WidgetToken token, bool dark = false) {
        return std::get<Color>(dark ? dark_token_value(token) : default_token_value(token));
    };
    Fixture light;
    const auto& card = light.style("toasts-saved");
    check(card.background == color(WidgetToken::surface) && card.border_color == color(WidgetToken::border) &&
              card.color == color(WidgetToken::text) && card.border == Edges{1, 1, 1, 1} &&
              card.corner_radius == std::get<float>(default_token_value(WidgetToken::surface_radius)) &&
              light.style("toasts-saved-message").color == color(WidgetToken::text),
          "Without a theme a toast is a surface card with body text");
    check(light.style("toasts-saved-action").color == color(WidgetToken::accent) &&
              light.style("toasts-saved-dismiss").color == color(WidgetToken::text_secondary) &&
              light.style("toasts-saved-action").background == Color{0, 0, 0, 0} &&
              light.style("toasts-saved-action").border == Edges{} && !light.style("toasts-saved-action").outline &&
              light.style("toasts-saved-action").padding == Edges{2, 8, 2, 8},
          "The action reads the accent and Dismiss the secondary text, on no fill and without a border");
    check(light.style("toasts").gap == std::get<float>(default_token_value(WidgetToken::gap)) &&
              light.style("toasts-saved-body").gap == light.style("toasts").gap,
          "The stack and the body read the group gap");

    const auto dark_theme_value = dark_theme();
    Fixture dark(sample(), {.node = {.id = "toasts"}}, {480, 240}, &dark_theme_value);
    check(dark.style("toasts-saved").background == color(WidgetToken::surface, true) &&
              dark.style("toasts-saved-message").color == color(WidgetToken::text, true) &&
              dark.style("toasts-saved-action").color == color(WidgetToken::accent, true) &&
              dark.style("toasts-saved-mark").background == light.style("toasts-saved-mark").background,
          "The dark theme changes the token values and keeps the severity marks");
    for (const auto* id : {"toasts", "toasts-saved", "toasts-saved-message", "toasts-saved-action",
                           "toasts-saved-dismiss", "toasts-failed"})
        check(dark.border(id) == light.border(id), std::string("Switching themes keeps ") + id + " in place");

    // Hover and press change only colors and focus adds an outline, so the action's label stays where it is.
    const auto action = *light.tree->find("toasts-saved-action");
    const auto stateful = [&](InteractionState state) {
        const StyleSheet sheet;
        return take(resolve_styles(
            {light.tree.get(), &sheet, state, light.authored.styles, nullptr, light.authored.defaults}))[action.index];
    };
    const auto hover = stateful({.hovered = {action}});
    const auto pressed = stateful({.active = {action}});
    const auto focused = stateful({.focused = action});
    check(hover.background == color(WidgetToken::control_hover) &&
              pressed.background == color(WidgetToken::control_pressed) && focused.outline &&
              focused.outline->color == color(WidgetToken::focus) && focused.outline->width == 2.f &&
              focused.padding == hover.padding && focused.border == hover.border,
          "The buttons fill on hover and press and show a focus outline without changing their box");

    StyleSheet sheet;
    sheet.rules.push_back(
        {.selector = StyleSelector::of_class("notices::toast"), .declarations = {.background = Color{0, 0, 1, 1}}});
    sheet.rules.push_back(
        {.selector = StyleSelector::of_class("notices::mark"), .declarations = {.background = Color{1, 0, 1, 1}}});
    sheet.rules.push_back(
        {.selector = StyleSelector::of_class("notices::dismiss"), .declarations = {.color = Color{1, 0, 0, 1}}});
    Fixture styled(
        sample(), {.node = {.id = "toasts", .classes = {"notices"}}, .button = {.style = {.color = Color{0, 1, 0, 1}}}},
        {480, 240}, &dark_theme_value, sheet);
    check(styled.style("toasts-saved").background == Color{0, 0, 1, 1} &&
              styled.style("toasts-failed-mark").background == Color{1, 0, 1, 1} &&
              styled.style("toasts-saved-dismiss").color == Color{0, 1, 0, 1},
          "Sheet rules replace the card and mark looks, and button styles come last");
    for (const auto& [id, part] : {std::pair{"toasts-saved", "toast"}, std::pair{"toasts-saved-mark", "mark"},
                                   std::pair{"toasts-saved-body", "body"}, std::pair{"toasts-saved-message", "message"},
                                   std::pair{"toasts-saved-dismiss", "dismiss"}})
        check(find(styled.authored.document.root, id).classes ==
                  std::vector<std::string>{std::string("notices::") + part},
              std::string(id) + " is the stack's " + part + " part");
}

void cpu_frame() {
    Fixture f;
    auto list = take(build_paint_list({f.tree.get(), f.styles, &f.layout, &f.text}));
    std::erase_if(list.commands,
                  [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
    std::vector<std::uint8_t> target(480 * 240 * 4);
    CpuRenderer renderer;
    renderer.set_target({{480, 240}, target});
    check(renderer.submit({1, {480, 240}, 1}, list).empty(), "The frame submits");
    const auto pixel = [&](Point at) {
        const auto index = (std::size_t(at.y) * 480 + std::size_t(at.x)) * 4;
        return std::array<std::uint8_t, 4>{target[index], target[index + 1], target[index + 2], target[index + 3]};
    };
    const auto success = pixel(f.center("toasts-saved-mark"));
    const auto error = pixel(f.center("toasts-failed-mark"));
    check(success[1] > success[0] && success[1] > success[2] && error[0] > error[1] && error[0] > error[2],
          "Marks paint green for success and red for errors");
    const auto body = f.border("toasts-saved-body");
    const auto inside = pixel({body.origin.x + 2, body.origin.y + 2});
    check(inside[0] == 255 && inside[1] == 255 && inside[2] == 255,
          "The toast paints its white surface over the content");

    const auto hit = take(hit_test({f.tree.get(), f.styles, &f.layout}, f.center("toasts-saved-message")));
    check(hit.target && f.tree->get(*hit.target)->id == "toasts-saved-message",
          "A press on a toast hits the toast, not the content below it");
    const auto beside = take(hit_test({f.tree.get(), f.styles, &f.layout}, {20, 200}));
    check(beside.target && f.tree->get(*beside.target)->id == "content", "Content outside the stack stays reachable");
}
} // namespace

int main() {
    try {
        durations();
        notice();
        composition();
        diagnostics();
        semantics();
        document_vocabulary();
        look();
        cpu_frame();
        std::cout << "Toast durations, composition, look, diagnostics, semantics, document vocabulary and CPU frame "
                     "checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
