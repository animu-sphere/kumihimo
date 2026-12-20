#include <kumihimo/ui/serialization.hpp>
#include <kumihimo/ui/tree.hpp>
#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/ui/async.hpp>
#include <kumihimo/ui/component.hpp>
#include <kumihimo/ui/component_mount.hpp>
#include <kumihimo/ui/component_tree_mount.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/input/text_edit.hpp>
#include <kumihimo/input/popup.hpp>
#include <concepts>
#include <iostream>

// This requires the target's transitive C++20 feature on the host executable.
static_assert(std::equality_comparable<kumihimo::UiDocument>);

int main() {
    kumihimo::authoring::Session form;
    const auto field = form.state("field", std::string("Ready"));
    const auto label = form.computed("label", [field] { return field.read() + "!"; });
    const auto authored = form.lower(kumihimo::authoring::Column({kumihimo::authoring::Text(label)}));
    if (!authored ||
        authored.value->document.root.children[0].properties.at("text") != kumihimo::Property{std::string("Ready!")})
        return 42;
    const auto checked = form.state("checked", true);
    const auto checkbox = form.lower(
        kumihimo::authoring::Checkbox("Feature", checked, "toggle", {.node = {.id = "feature"}}), {{"toggle"}});
    if (!checkbox ||
        checkbox.value->document.root.children[0].properties.at("text") != kumihimo::Property{std::string("[x]")})
        return 43;
    const auto editing = kumihimo::make_text_edit_state(1, "日本😀");
    if (!editing) return 40;
    const auto input = form.lower(
        kumihimo::authoring::TextInput("Username", *editing.value, "edit", {.node = {.id = "username"}}), {{"edit"}});
    if (!input || input.value->document.root.properties.at("edit_value") != kumihimo::Property{editing.value->text} ||
        input.value->document.root.children[1].children[0].properties.at("text") !=
            kumihimo::Property{editing.value->text} ||
        input.value->document.root.children[2].properties.at("text") !=
            kumihimo::Property{std::string("Selection 10:10")})
        return 44;
    const auto erased = kumihimo::edit_text(*editing.value, {1, editing.value->revision, kumihimo::TextEditErase{}});
    if (!erased || erased.value->text != "日本" ||
        kumihimo::edit_text(*erased.value, {1, editing.value->revision, kumihimo::TextEditInsert{"stale"}}))
        return 41;
    namespace ui = kumihimo::authoring;
    const kumihimo::ValidationContext popup_actions{{"open", "choose"}};
    const auto popup_form =
        form.lower(ui::Column({ui::Button("Open", "open", {.node = {.id = "anchor"}}),
                               ui::Popup("anchor", {ui::Button("Choose", "choose", {.node = {.id = "choice"}})},
                                         {.node = {.id = "popup"}, .open = true}),
                               ui::Tooltip("anchor", "Help", {.node = {.id = "help"}})}),
                   popup_actions);
    if (!popup_form) return 45;
    const auto popup_tree = kumihimo::UiTree::create(popup_form.value->document, popup_actions);
    if (!popup_tree) return 46;
    const kumihimo::StyleSheet popup_sheet;
    const auto popup_styles =
        kumihimo::resolve_styles({popup_tree.value->get(), &popup_sheet, {}, popup_form.value->styles});
    if (!popup_styles) return 47;
    kumihimo::PlaceholderTextShaper popup_text;
    const auto popup_layout =
        kumihimo::compute_layout({popup_tree.value->get(), *popup_styles.value, {200, 120}, &popup_text});
    if (!popup_layout) return 48;
    const kumihimo::HitTestInput popup_hit{popup_tree.value->get(), *popup_styles.value, &*popup_layout.value};
    kumihimo::PopupDispatcher popup("popup");
    kumihimo::TooltipDispatcher tooltip("anchor");
    const auto opened = popup.refresh(popup_hit);
    const auto help = tooltip.refresh(popup_hit, (*popup_tree.value)->find("anchor"));
    if (!opened || opened.value->focus != (*popup_tree.value)->find("choice") || !help || !help.value->visible)
        return 49;
    kumihimo::PointerDispatcher pointer(kumihimo::PointerSnapshotPolicy::compatible_author_ids);
    const auto pressed =
        pointer.dispatch(popup_hit, {std::chrono::microseconds{1}, kumihimo::PointerDown{{1}, {1, 1}}});
    if (!pressed || pressed.value->pointers.size() != 1 ||
        pressed.value->pointers[0].pressed != (*popup_tree.value)->find("anchor"))
        return 56;
    const auto replacement = kumihimo::UiTree::create(popup_form.value->document, popup_actions);
    if (!replacement) return 57;
    const auto replacement_layout =
        kumihimo::compute_layout({replacement.value->get(), *popup_styles.value, {200, 120}, &popup_text});
    if (!replacement_layout) return 58;
    const kumihimo::HitTestInput replacement_hit{replacement.value->get(), *popup_styles.value,
                                                 &*replacement_layout.value};
    const auto retained = pointer.refresh(replacement_hit);
    const auto released =
        pointer.dispatch(replacement_hit, {std::chrono::microseconds{2}, kumihimo::PointerUp{{1}, {1, 1}}});
    if (!retained || !released ||
        released.value->actions !=
            std::vector<kumihimo::ActionRequest>{{"activate", "open", *(*replacement.value)->find("anchor")}})
        return 59;
    const auto collections = form.lower(
        ui::Column({ui::TreeView("Folders", "child",
                                 {{"folder", "Folder", "choose", "open", true, false, {{"child", "Child", "choose"}}}},
                                 {.node = {.id = "folders"}}),
                    ui::ListView("Items", "item", {{"item", "Item", "choose"}}, {.node = {.id = "items"}})}),
        popup_actions);
    if (!collections ||
        collections.value->document.root.children[0].children[2].properties.at("selected") !=
            kumihimo::Property{true} ||
        collections.value->document.root.children[1].children[1].properties.at("selected") != kumihimo::Property{true})
        return 50;
    const auto menus = form.lower(
        ui::Column({ui::Button("Actions", "open", {.node = {.id = "menu-anchor"}}),
                    ui::Menu("Actions", "menu-anchor", {{"choose", "Choose", "choose"}}, {.node = {.id = "menu"}}),
                    ui::ContextMenu("Actions", "menu-anchor", {40, 50}, {{"choose", "Choose", "choose"}},
                                    {.node = {.id = "context"}})}),
        popup_actions);
    if (!menus ||
        menus.value->document.root.children[1].properties.at("collection_role") !=
            kumihimo::Property{std::string("menu")} ||
        menus.value->document.root.children[2].properties.at("popup_x") != kumihimo::Property{40.0})
        return 51;
    const auto menus_tree = kumihimo::UiTree::create(menus.value->document, popup_actions);
    if (!menus_tree) return 52;
    const auto menus_styles =
        kumihimo::resolve_styles({menus_tree.value->get(), &popup_sheet, {}, menus.value->styles});
    if (!menus_styles) return 53;
    const auto menus_layout =
        kumihimo::compute_layout({menus_tree.value->get(), *menus_styles.value, {200, 120}, &popup_text});
    if (!menus_layout) return 54;
    kumihimo::MenuDispatcher context_menu("context");
    const auto context_open =
        context_menu.dispatch({menus_tree.value->get(), *menus_styles.value, &*menus_layout.value},
                              {std::chrono::microseconds{1}, kumihimo::KeyDown{kumihimo::Key::f10, {true}}},
                              (*menus_tree.value)->find("menu-anchor"));
    if (!context_open || !context_open.value->open_at || !context_open.value->consumed) return 55;
    kumihimo::UiDocument document;
    document.root.id = "panel";
    kumihimo::UiNode title;
    title.kind = kumihimo::NodeKind::text;
    title.id = "title";
    title.properties["text"] = std::string("Kumihimo / クミヒモ");
    document.root.children.push_back(title);

    const auto saved = kumihimo::save_document(document);
    if (!saved) return 1;
    const auto loaded = kumihimo::load_document(*saved.value);
    if (!loaded || *loaded.value != document) return 2;
    const auto tree = kumihimo::UiTree::create(*loaded.value);
    if (!tree || (*tree.value)->size() != 2) return 3;
    const auto target = (*tree.value)->find("title");
    if (!target || (*tree.value)->get(*target)->properties.at("text") != title.properties.at("text")) return 4;
    kumihimo::CpuFrameCapture frames;
    const kumihimo::UiDrawList paint{{kumihimo::DrawRect{{{0, 0}, {1, 1}}, {1, 0, 0, 1}}}};
    const auto capture = frames.capture({0, {1, 1}, 1, {1, 1}, &paint});
    if (!capture || capture.value->pixels != std::vector<std::uint8_t>{255, 0, 0, 255}) return 5;
    const kumihimo::UiDrawList gradient{{kumihimo::DrawRect{
        {{0, 0}, {1, 1}},
        {},
        0,
        kumihimo::LinearGradient{
            .start = {0, 0},
            .end = {1, 0},
            .stops = {{.1f, {1, 0, 0, 1}}, {.5f, {1, 0, 0, 1}}, {.5f, {0, 0, 1, 1}}, {.9f, {0, 0, 1, 1}}}}}}};
    const auto gradient_capture = frames.capture({0, {1, 1}, 1, {1, 1}, &gradient});
    if (!gradient_capture || gradient_capture.value->pixels != std::vector<std::uint8_t>{0, 0, 255, 255}) return 60;
    const kumihimo::UiDrawList radial{{kumihimo::DrawRect{
        {{0, 0}, {1, 1}},
        {},
        0,
        kumihimo::RadialGradient{
            .center = {.5f, .5f}, .radius = {.5f, .25f}, .stops = {{0, {0, 1, 0, 1}}, {.5f, {0, 0, 1, 1}}}}}}};
    const auto radial_capture = frames.capture({0, {1, 1}, 1, {1, 1}, &radial});
    if (!radial_capture || radial_capture.value->pixels != std::vector<std::uint8_t>{0, 255, 0, 255}) return 61;
    // The only pixel center is the conic center, whose progress is 0.
    const kumihimo::UiDrawList conic{{kumihimo::DrawRect{
        {{0, 0}, {1, 1}},
        {},
        0,
        kumihimo::ConicGradient{.start_angle = 45, .stops = {{0, {0, 1, 0, 1}}, {.5f, {0, 0, 1, 1}}}}}}};
    const auto conic_capture = frames.capture({0, {1, 1}, 1, {1, 1}, &conic});
    if (!conic_capture || conic_capture.value->pixels != std::vector<std::uint8_t>{0, 255, 0, 255}) return 62;
    kumihimo::ReactiveRuntime runtime;
    kumihimo::AsyncValue asset(runtime, runtime.root(), "asset", kumihimo::PropertyType::string);
    const auto attempt = asset.begin("host-request");
    if (!attempt || !asset.complete(attempt.value->attempt, std::string("Ready"))) return 6;
    runtime.flush();
    const auto observed = asset.snapshot(runtime);
    if (observed.status != kumihimo::AsyncStatus::ready || std::get<std::string>(observed.value->value) != "Ready")
        return 7;
    kumihimo::Theme theme;
    const kumihimo::Color ink{0.2f, 0.4f, 0.8f, 1};
    theme.variables = {{"ink", kumihimo::ThemeValue{ink}}};
    theme.defaults.rules = {{kumihimo::StyleSelector::of_id("panel"), {}, {{"color", {"ink", {}}}}}};
    const kumihimo::StyleSheet sheet;
    const auto styles = kumihimo::resolve_styles({tree.value->get(), &sheet, {}, {}, &theme});
    if (!kumihimo::validate(theme).empty() || !styles || styles.value->at(target->index).color != ink) return 8;
    kumihimo::ComponentDescription component;
    component.kind = "panel";
    component.document = document;
    component.props = {{"caption", kumihimo::PropertyType::string, {}}};
    component.properties = {{"caption", "title", "text"}};
    kumihimo::ComponentArguments arguments;
    arguments.props["caption"] = title.properties.at("text");
    const kumihimo::SourceLocation origin{"fixture:consumer", {0, 8}};
    arguments.sources = kumihimo::ComponentArgumentSources{origin, {{"caption", origin}}, {}, {}};
    const auto bound = kumihimo::lower_component(runtime, component, arguments);
    if (!kumihimo::validate_source_location(origin, "/origin").empty() || !bound || bound.value->document != document ||
        !bound.value->sources || !kumihimo::validate_sources(bound.value->document, *bound.value->sources).empty() ||
        bound.value->sources->nodes[1].property_arguments.at("text") != origin)
        return 9;
    arguments.props["caption"] = kumihimo::Property{true};
    const auto rejected = kumihimo::lower_component(runtime, component, arguments);
    if (rejected || rejected.diagnostics.empty() || !rejected.diagnostics[0].source ||
        rejected.diagnostics[0].source->location != origin ||
        rejected.diagnostics[0].source->origin != kumihimo::DiagnosticOrigin::argument)
        return 10;
    std::vector<kumihimo::Diagnostic> diagnostics{
        {"fixture", kumihimo::Severity::warning, "/root/children/0/properties/text", "Caption", {}}};
    if (!kumihimo::locate_diagnostics(bound.value->document, *bound.value->sources, diagnostics).empty() ||
        !diagnostics[0].source || diagnostics[0].source->location != origin)
        return 11;
    component.local_state = {{"pinned", kumihimo::PropertyType::boolean, kumihimo::Property{false}}};
    component.cleanups = {"detach"};
    kumihimo::ComponentCollection components(runtime.owner(runtime.root(), "components"));
    int setups = 0;
    const std::vector<kumihimo::ComponentMount> mounts{
        {"panel",
         &component,
         [&](kumihimo::ReactiveRuntime& setup_runtime, const kumihimo::ComponentSetup& setup) {
             ++setups;
             const auto pinned = setup.state<bool>("pinned");
             if (!pinned || setup.instance().key != "panel") throw std::runtime_error("Invalid setup state");
             pinned.value->write(true);
             (void)setup_runtime;
         },
         {{"detach", [] {}}}}};
    if (!components.reconcile(runtime, mounts)) return 12;
    const auto local = components.state<bool>("panel", "pinned");
    if (!local || !local.value->read() || !components.reconcile(runtime, mounts) || setups != 1 ||
        !components.state<bool>("panel", "pinned").value->read())
        return 13;
    kumihimo::ComponentTreeCollection invocation_tree(runtime.owner(runtime.root(), "invocations"));
    kumihimo::ComponentInvocation invocation{component, {}, {}};
    invocation.component.async = {{"work", kumihimo::PropertyType::boolean}};
    invocation.component.effects = {{"observe-pin", kumihimo::PropertyType::boolean, kumihimo::EffectPhase::notify}};
    invocation.arguments.props["caption"] = title.properties.at("text");
    int detached = 0;
    int declared_cleanups = 0;
    int effect_factories = 0, notifications = 0, effect_closed = 0;
    const std::vector<kumihimo::ComponentInvocationMount> invocation_mounts{
        {"panel",
         [&](kumihimo::ReactiveRuntime& setup_runtime, const kumihimo::ComponentSetup& setup) {
             setup.state<bool>("pinned").value->write(true);
             const auto work = *setup.async("work").value;
             (void)setup_runtime;
             if (!work.begin("host-request")) throw std::runtime_error("Invalid host request");
         },
         {{"detach", [&] { ++declared_cleanups; }}},
         {{"observe-pin",
           [&](const kumihimo::ComponentSetup& setup) {
               ++effect_factories;
               const auto pinned = *setup.state<bool>("pinned").value;
               return kumihimo::component_effect<bool>([pinned] { return pinned.read(); },
                                                       [&](bool value) {
                                                           if (!value)
                                                               throw std::runtime_error("Wrong published pin value");
                                                           ++notifications;
                                                           return [&] { ++effect_closed; };
                                                       });
           }}},
         {{"work", [&](const kumihimo::AsyncAttempt& address) {
               if (address.request() != "host-request" || address.sequence() != 1)
                   throw std::runtime_error("Wrong work address");
               ++detached;
           }}}}};
    const auto mounted = invocation_tree.reconcile(runtime, {&invocation, 1}, invocation_mounts);
    if (!mounted || !mounted.value->instances[0].state<bool>("pinned").value->read() ||
        !invocation_tree.reconcile(runtime, {&invocation, 1}, invocation_mounts).value->created.empty())
        return 14;
    runtime.flush();
    if (!kumihimo::lower_component_tree(runtime, {&invocation, 1})) return 15;
    if (effect_factories != 1 || notifications != 0 || runtime.publish() != 1 ||
        !runtime.deliver_effects(kumihimo::EffectPhase::notify).empty() || notifications != 1)
        return 17;
    if (!invocation_tree.reconcile(runtime, {}, {}) || detached != 0 || declared_cleanups != 0 ||
        !runtime.deliver_cleanups().empty() || detached != 1 || declared_cleanups != 1 ||
        !runtime.deliver_cleanups().empty() || detached != 1 || declared_cleanups != 1 || effect_closed != 1)
        return 16;
    std::cout
        << "Source consumer: JSON, tree, CPU capture, async detachment, declared cleanup/effects/async, theme, component origins, diagnostics and invocation setup agree.\n";
}
