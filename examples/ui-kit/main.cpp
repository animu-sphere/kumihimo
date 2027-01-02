// The UI Kit reference application: every widget in the default look on one screen. ui-kit.kumihimo shows each
// widget kind that `kumihimo_view schema` lists; the cards below it show the C++-only widgets, composed with the
// same runtime and the view's card styles. app-screen.kumihimo is an application screen, a header, a sidebar, a
// toolbar, a card grid and a footer, which AppScreen also composes in C++. Without arguments it checks the inventory
// against the schema and this file's C++-only table, and the application screen's two forms against each other at
// three window sizes. EdgeBoard shows the shared primitives' rounded, thin and translucent edges beside a few widgets,
// recorded at several device scales. --snapshot writes a named scenario as a snapshot bundle, without a window.
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/ui/view_schema.hpp>
#include <kumihimo/semantics/semantics.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/inspection/offscreen_runner.hpp>
#include <kumihimo/snapshot/snapshot_bundle.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iostream>
#include <optional>
#include <numeric>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string_view>
#ifdef KUMIHIMO_EXAMPLE_LIBRARY
#include "screen.hpp"
#elif defined(_WIN32)
#include "../settings-starter/native_win32.hpp"
#endif
#include "../inspector-hierarchy/reference_fonts.hpp"

using namespace kumihimo;
namespace ui = kumihimo::authoring;
using namespace std::string_literals;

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
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

// A widget kind's name in kebab case, such as "combo-box" for ComboBox: the ID of its sample on the screen.
std::string kebab(std::string_view kind) {
    std::string id;
    for (const char c : kind) {
        if (std::isupper(static_cast<unsigned char>(c)) && !id.empty()) id += '-';
        id += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return id;
}

// The public widgets of the C++ authoring API that a view cannot write, from kumihimo/ui/authoring.hpp. Each
// widget's sample carries kebab(name) as its ID, on the launch screen or, for an overlay, on the screen of the
// snapshot scenario that opens it, so nothing is left out silently.
struct CppWidget {
    std::string_view name;
    std::string_view scenario; // Empty when the launch screen shows it.
};
constexpr CppWidget cpp_widgets[] = {
    {"Label", {}},
    {"RichText", {}},
    {"Spacer", {}},
    {"HorizontalSeparator", {}},
    {"VerticalSeparator", {}},
    {"TextEditor", {}},
    {"FilePathInput", {}},
    {"SearchableComboBox", {}},
    {"ListView", {}},
    {"DataGrid", {}},
    {"PropertyGrid", {}},
    {"Breadcrumb", {}},
    {"StatusBar", {}},
    {"Spinner", {}},
    {"ToastStack", {}},
    {"DockSpace", {}},
    {"Popup", "overlays"},
    {"Portal", "overlays"},
    {"Modal", "modal"},
    {"CommandPalette", "palette"},
};

// The view widget kinds that lie over the screen, shown on the screen of the scenario that opens them.
constexpr CppWidget view_overlays[] = {{"Dialog", "dialog"},    {"FloatingPanel", "panel"},
                                       {"Tooltip", "overlays"}, {"DragPreview", "overlays"},
                                       {"Menu", "overlays"},    {"ContextMenu", "overlays"}};

constexpr Size viewport{1360, 1540};

std::string read_file(const char* path) {
    std::ifstream file(path, std::ios::binary);
    require(bool(file), "Cannot read "s + path);
    std::ostringstream source;
    source << file.rdbuf();
    return source.str();
}

// What a screen measures and draws text with: the placeholder, which needs no font, or the borrowed real fonts of a
// --fonts run, whose font roles every theme the screen shows then carries.
struct ScreenText {
    PlaceholderTextShaper placeholder;
    TextShaper* fonts = nullptr;
    FontRoles roles;
    ScreenText() = default;
    explicit ScreenText(const reference_fonts::Fonts* real) {
        if (!real) return;
        fonts = real->shaper.get();
        roles = real->roles;
    }
    TextShaper* shaper() { return fonts ? fonts : &placeholder; }
    Theme themed(Theme theme) const {
        set_font_roles(theme, roles);
        return theme;
    }
};

// One runtime showing the whole screen: the loaded view, then the C++-only cards, under the view's Kit canvas.
class Kit {
public:
    // The view's styles resolve after the runtime's sheet, so the C++ cards can use its classes too.
    explicit Kit(FrameProfiler* profiler = nullptr, ScreenText text = {})
        : text_(std::move(text)),
          view_(take(ui::Runtime::load_view(read_file(UI_KIT_VIEW), "ui-kit.kumihimo",
                                            [](std::string_view file) {
                                                return file == "icons/plus.svg" ? std::optional(read_file(UI_KIT_PLUS))
                                                                                : std::nullopt;
                                            }))),
          sheet_(take(view_.sheet())), theme_(text_.themed(default_theme())),
          app_({.viewport = viewport,
                .text = text_.shaper(),
                .sheet = &sheet_,
                .theme = text_.fonts ? &theme_ : nullptr,
                .profiler = profiler}),
          // Every control's action: the screen shows the look, so its commands change nothing.
          activate_(take(app_.command(ui::Command("ui_kit.activate", "Activate").run([](ui::Change&) {})))),
          scroll_(take(app_.command(ui::Command("ui_kit.scroll", "Scroll").run([](ui::Change&) {})))),
          notes_(app_.state("notes",
                            take(app_.text_edit_state("A declarative,\nGPU-native UI runtime.", TextLines::multiple)))),
          overlay_(app_.state("overlay", std::string())), context_(app_.state("context_at", Point{})),
          drag_(app_.state("drag_at", std::optional<Point>{})) {
        names_.command(activate_).command(scroll_);
        names_.scroll_boxes([this](std::string_view id) { return app_.scroll(id); });
        bind_view_states();
        names_.list("table_rows", ui::Value<std::vector<ui::ViewRecord>>(
                                      std::vector<ui::ViewRecord>{{{"name", "hero.png"s}, {"kind", "Image"s}},
                                                                  {{"name", "theme.kumihimo"s}, {"kind", "View"s}},
                                                                  {{"name", "aurora.slang"s}, {"kind", "Shader"s}}}));
        names_.data("drag_at", ui::Value<std::optional<Point>>(drag_));
        names_.data("context_at", ui::Value<Point>(context_));
        names_.element("host_panel", [] { return ui::Text("Composed in C++").id("host-element"); });
        names_.data("scene", ui::Value<ui::SharedRows<ui::TreeItem>>(ui::share_rows(scene_rows())));
        const auto act = activate_.id();
        names_.data(
            "prim_rows",
            ui::Value<ui::SharedRows<ui::TreeTableRow>>(ui::share_rows(std::vector<ui::TreeTableRow>{
                {"scene", {{"Scene"}, {"3 prims"}}, act, act, true, false, {{"cube", {{"Cube"}, {"Mesh"}}, act}}}})));
        std::vector<std::string> assets;
        for (int i = 1; i <= 60; ++i) assets.push_back("Asset " + std::to_string(i));
        names_.list("virtual_assets", ui::Value<std::vector<std::string>>(std::move(assets)));
        names_.virtual_layouts([this](std::string_view id) { return app_.virtual_layout(id); });
        names_.data("frames", ui::Value<std::vector<ui::PlotSeries>>(std::vector<ui::PlotSeries>{
                                  {"update", "Update", {4, 5, 4.5, 6, 5, 7, 5.5, 6}},
                                  {"render", "Render", {9, 10, 8, 11, 12, 10, 9, 11}, Color{.85f, .45f, .2f, 1}}}));
        take(app_.mount([this] { return compose(); }));
    }

    ui::Runtime& app() { return app_; }
    TextShaper& text() { return *text_.shaper(); }
    void show(Theme theme) {
        take(app_.update([&](ui::Change& change) { change.theme(text_.themed(std::move(theme))); }));
    }
    // Opens the named overlays: "overlays" for the anchored and floating ones, at most one of which is a menu at
    // a position, "choices" for the choice lists and a submenu, or "modal", "dialog", "panel" or "palette" for one
    // Modal. A Popup's anchor and a pointer are positions on the accepted screen, so the overlays open
    // after it is laid out.
    void open(std::string overlays, Point context = {}, std::optional<Point> drag = {}) {
        take(app_.update([&](ui::Change& change) {
            const bool choices = overlays == "choices";
            change.set(theme_open_, choices);
            change.set(density_open_, choices);
            change.set(dialog_open_, overlays == "dialog");
            change.set(panel_open_, overlays == "panel");
            change.set(tooltip_open_, overlays == "overlays");
            change.set(open_menu_, choices || overlays == "overlays" ? "file"s : ""s);
            change.set(open_submenus_, choices ? std::vector{"recent"s} : std::vector<std::string>{});
            change.set(overlay_, std::move(overlays));
            change.set(context_, context);
            change.set(drag_, drag);
        }));
    }

private:
    // A runtime state the view binds by the same name.
    template<class T> Signal<T> state(std::string name, T initial) {
        auto signal = app_.state(name, std::move(initial));
        names_.state(std::move(name), signal);
        return signal;
    }
    Signal<TextEditState> text_state(std::string name, std::string text) {
        return state(std::move(name), take(app_.text_edit_state(std::move(text))));
    }
    void bind_view_states() {
        state("notify", true);
        state("beta", false);
        state("wifi", true);
        state("sync", false);
        text_state("project", "Kumihimo");
        text_state("empty_name", "");
        text_state("search", "");
        state("prim", std::string("cube"));
        text_state("opacity_draft", "0.8");
        state("opacity", .8f);
        text_state("position_x_draft", "12");
        state("position_x", 12.f);
        text_state("position_y_draft", "0");
        state("position_y", 0.f);
        text_state("position_z_draft", "-4");
        state("position_z", -4.f);
        state("volume", 72);
        state("roughness", .35f);
        state("tab", std::string("overview"));
        state("general_open", true);
        state("advanced_open", false);
        state("theme", std::string("light"));
        theme_open_ = state("theme_open", false);
        state("density", std::string("standard"));
        density_open_ = state("density_open", false);
        dialog_open_ = state("dialog_open", false);
        panel_open_ = state("panel_open", false);
        tooltip_open_ = state("tooltip_open", false);
        open_menu_ = state("open_menu", std::string());
        open_submenus_ = app_.state("open_submenus", std::vector<std::string>{});
        names_.list("open_submenus", ui::Value<std::vector<std::string>>(open_submenus_));
        state("quality", std::string("final"));
        state("tint", HsvColor{245, .6, .85});
        state("tint_open", false);
        state("sidebar", 120.f);
        state("upper", 44.f);
    }

    // The rows both trees show, the view's and the virtual one.
    std::vector<ui::TreeItem> scene_rows() const {
        const std::string act = activate_.id();
        return {{"scene", "Scene", act, act, true, false, {{"cube", "Cube", act}, {"light", "Light", act}}},
                {"assets", "Assets", act}};
    }

    // The class of one of the view's styles, which the C++ widgets share.
    std::string style(std::string_view name) const { return take(view_.style_class(name)); }
    ui::Element card(std::string id, std::string heading, std::vector<ui::Element> children) const {
        children.insert(children.begin(), ui::Text(std::move(heading)).classes({style("Heading")}));
        return ui::Column(std::move(children)).id(std::move(id)).classes({style("Card")});
    }
    ui::Element lane(std::string id, std::vector<ui::Element> cards) const {
        return ui::Column(std::move(cards)).id(std::move(id)).classes({style("Lane")});
    }

    ui::Element compose() {
        const std::string act = activate_.id();
        const auto shown = overlay_.read();
        auto view = take(view_.compose(names_));
        const bool choices = shown == "choices";
        auto searchable = ui::SearchableComboBox(
            "Font", take(app_.text_edit_state("Inter")), "inter",
            {{"inter", "Inter", act}, {"noto", "Noto Sans CJK", act}, {"mono", "JetBrains Mono", act}}, {act, act},
            {.node = {.id = "searchable-combo-box"},
             .open = choices,
             .active = choices ? std::optional<std::string>("inter") : std::nullopt,
             .placeholder = "Choose a font"});
        const auto tree = scene_rows();
        std::vector<ui::ListItem> many;
        for (int i = 1; i <= 40; ++i) many.push_back({"item" + std::to_string(i), "Item " + std::to_string(i), act});
        const std::vector<ui::TableColumn> columns{{"name", "Name"}, {"value", "Value"}};
        const DockLayout dock{dock_split("root", DockAxis::horizontal, 110, dock_stack("left", {"scene"}, "scene"),
                                         dock_stack("right", {"properties", "log"}, "properties"))};

        std::vector<ui::Element> cpp{
            ui::Text("C++-only widgets: written with the C++ authoring API").classes({style("Heading")}),
            ui::Row(
                {
                    lane(
                        "lane-text",
                        {card("card-labels", "Labels and text",
                              {ui::Label("Notes", "text-editor").id("label"),
                               ui::RichText({ui::RichSpan{"Rich text mixes "}, ui::Strong("bold runs"),
                                             ui::RichSpan{", "}, ui::RichSpan{"sizes", {.text = {.size = 20.f}}},
                                             ui::RichSpan{" and "}, ui::RichLink{"docs", "links", act}},
                                            {.node = {.id = "rich-text"}}),
                               ui::HorizontalSeparator().id("horizontal-separator"),
                               ui::Row({ui::Text("Left"), ui::Spacer().id("spacer"),
                                        ui::VerticalSeparator().id("vertical-separator").height(20), ui::Text("Right")})
                                   .classes({style("Inline")})}),
                         card("card-editing", "Editing",
                              {ui::TextEditor("Notes", ui::bind(notes_), {.node = {.id = "text-editor"}}),
                               ui::FilePathInput("Output", take(app_.text_edit_state("C:/kumihimo/out.png")),
                                                 {act, act}, {.node = {.id = "file-path-input"}}),
                               std::move(searchable.field)})}),
                    lane("lane-collections",
                         {card("card-lists", "Lists",
                               {ui::ListView("Layers", std::string("normal"),
                                             {{"normal", "Normal", act}, {"overlay", "Overlay", act}},
                                             {.node = {.id = "list-view"}})}),
                          card("card-virtual", "Virtual collections",
                               {ui::ListView(
                                    "Items",
                                    std::string("item2"), many,
                                    {.node = {.id = "virtual-list-view", .style = {.height = Dimension::points(88)}},
                                     .virtual_rows = ui::VirtualRows{app_.virtual_layout("virtual-list-view")}}),
                                ui::TreeView(
                                    "Scene",
                                    std::string("light"), tree,
                                    {.node = {.id = "virtual-tree-view", .style = {.height = Dimension::points(88)}},
                                     .virtual_rows = ui::VirtualRows{app_.virtual_layout("virtual-tree-view")}})})}),
                    lane("lane-data",
                         {card("card-grids", "Grids",
                               {ui::DataGrid("Materials", columns,
                                             {{"metal", {{"Metal"}, {"0.9", act}}}, {"wood", {{"Wood"}, {"0.1", act}}}},
                                             {.node = {.id = "data-grid"}})}),
                          card("card-properties", "Properties",
                               {ui::PropertyGrid(
                                   {ui::InspectorRow("Name", "property-name", ui::Text("Cube").id("property-name")),
                                    ui::InspectorRow("Kind", "property-kind", ui::Text("Mesh").id("property-kind"))},
                                   {.node = {.id = "property-grid"}})}),
                          card("card-dock", "Docking",
                               {ui::DockSpace("Panels", dock,
                                              {{"scene", "Scene", act, {ui::Text("Scene panel")}},
                                               {"properties", "Properties", act, {ui::Text("Properties panel")}, act},
                                               {"log", "Log", act, {ui::Text("Log panel")}}},
                                              {.node = {.id = "dock-space", .style = {.height = Dimension::points(96)}},
                                               .resize_action = act})})}),
                    lane("lane-chrome",
                         {card("card-chrome", "Application chrome",
                               {ui::Button("Disabled", act, {.node = {.id = "button-disabled"}, .disabled = true}),
                                ui::Breadcrumb("Location",
                                               {{"scene", "Scene", act}, {"cube", "Cube", act}, {"mesh", "Mesh"}},
                                               {.node = {.id = "breadcrumb"}})}),
                          card("card-spinner", "Spinner", {ui::Spinner("Loading", 3, {.node = {.id = "spinner"}})})}),
                })
                .classes({style("Lanes")}),
        };

        // The mark is decorative: the title beside it names the screen.
        std::vector<ui::Element> root{
            ui::Row({ui::Icon(read_file(UI_KIT_MARK), {.node = {.id = "kit-mark"}}).classes({style("Mark")}),
                     ui::Text("Kumihimo UI Kit",
                              {.id = "kit-title", .classes = {style("Title")}, .font_role = FontRole::heading})})
                .id("kit-brand")
                .classes({style("Brand")}),
            std::move(view)};
        for (auto& element : cpp) root.push_back(std::move(element));
        root.push_back(ui::StatusBar("Status",
                                     {{"widgets", "Default look"}, {"theme", "Light", ui::StatusPlacement::trailing}},
                                     {.node = {.id = "status-bar"}}));
        // Inset past the status bar it would otherwise cover.
        root.push_back(ui::ToastStack({{"saved", "Project saved", ui::ToastSeverity::success, {}, {}, act}},
                                      {.node = {.id = "toast-stack"}, .inset = 40}));
        root.push_back(std::move(searchable.list));
        for (auto& overlay : overlays(shown)) root.push_back(std::move(overlay));
        return ui::Column(std::move(root)).id("ui-kit").classes({style("Kit")});
    }

    // The C++-only overlays `shown` opens, composed only while open: an open Modal covers the screen, so the Modal,
    // the view's Dialog and the CommandPalette each have a screen of their own.
    std::vector<ui::Element> overlays(const std::string& shown) {
        const std::string act = activate_.id();
        std::vector<ui::Element> layers;
        if (shown == "overlays") {
            layers.push_back(
                ui::Popup("spinner", {ui::Text("Popup: anchored content"), ui::Button("Apply", act).id("popup-apply")},
                          {.node = {.id = "popup"}, .open = true}));
            layers.push_back(
                ui::Portal({ui::Text("Portal: content in the overlay layer")},
                           {.id = "portal",
                            .classes = {style("Card")},
                            .style = {.top = std::optional<float>{48.f}, .right = std::optional<float>{24.f}}}));
        } else if (shown == "modal") {
            layers.push_back(ui::Modal({ui::Column({ui::Text("Exporting frames").classes({style("Heading")}),
                                                    ui::ProgressBar("Frames", .4, {.node = {.id = "modal-progress"}})})
                                            .id("modal-card")
                                            .classes({style("Card")})
                                            .style({.width = Dimension::points(320),
                                                    .stack_horizontal = Align::center,
                                                    .stack_vertical = Align::center})},
                                       {.node = {.id = "modal"}, .open = true}));
        } else if (shown == "palette") {
            layers.push_back(ui::CommandPalette(
                "Commands", take(app_.text_edit_state("")), act,
                {{"open", "Open file", "File", "Ctrl+O", act},
                 {"save", "Save", "File", "Ctrl+S", act},
                 {"theme", "Toggle dark theme", "View", "", act},
                 {"tokens", "Show tokens", "View", "", act, true}},
                std::string("save"), {.node = {.id = "command-palette"}, .open = true, .detail = "Save the project"}));
        }
        return layers;
    }

    ScreenText text_;
    ui::LoadedView view_;
    StyleSheet sheet_;
    Theme theme_;
    ui::Runtime app_;
    ui::ViewScope names_;
    ui::CommandHandle activate_, scroll_;
    Signal<TextEditState> notes_;
    Signal<std::string> overlay_;
    Signal<bool> theme_open_, density_open_, dialog_open_, panel_open_, tooltip_open_;
    Signal<std::string> open_menu_;
    Signal<std::vector<std::string>> open_submenus_;
    Signal<Point> context_;
    Signal<std::optional<Point>> drag_;
};

// The center of the element with this author ID, where a pointer reaches it.
Point center(ui::Runtime& app, std::string_view id) {
    for (const auto& element : app.inspection().elements)
        if (element.id == id && element.geometry) {
            const auto& box = element.geometry->border_box;
            return {box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
        }
    throw std::runtime_error("The UI Kit shows no " + std::string(id));
}

#ifdef KUMIHIMO_EXAMPLE_LIBRARY
} // namespace

namespace kumihimo::examples {
struct UiKitScreen::Impl {
    ScreenText text;
    Kit kit;
};
UiKitScreen::UiKitScreen(FrameProfiler* profiler, const reference_fonts::Fonts* fonts)
    : impl_(new Impl{ScreenText(fonts), Kit(profiler, ScreenText(fonts))}) {}
UiKitScreen::~UiKitScreen() = default;
authoring::Runtime& UiKitScreen::app() { return impl_->kit.app(); }
Theme UiKitScreen::themed(Theme theme) const { return impl_->text.themed(std::move(theme)); }
Point UiKitScreen::center(std::string_view id) { return ::center(app(), id); }
} // namespace kumihimo::examples
#else

// The application screen in one window size, from app-screen.kumihimo or from compose_cpp(), which writes the same
// screen in C++: the same containers with the same layout fields, and the style module both load for paint only.
class AppScreen {
public:
    enum class Source { view, cpp };
    AppScreen(Size viewport, Source source, ScreenText text = {})
        : text_(std::move(text)),
          view_(take(ui::LoadedView::parse(read_file(UI_KIT_APP_VIEW), "app-screen.kumihimo", app_sources))),
          styles_(take(ui::LoadedStyles::parse(read_file(UI_KIT_APP_STYLES), app_styles))),
          sheet_(take(source == Source::view ? view_.sheet() : styles_.sheet())), theme_(text_.themed(default_theme())),
          app_({.viewport = viewport,
                .text = text_.shaper(),
                .sheet = &sheet_,
                .theme = text_.fonts ? &theme_ : nullptr}),
          activate_(take(app_.command(ui::Command("ui_kit.activate", "Activate").run([](ui::Change&) {})))) {
        names_.command(activate_);
        names_.scroll_boxes([this](std::string_view id) { return app_.scroll(id); });
        take(app_.mount(
            [this, source] { return source == Source::view ? take(view_.compose(names_)) : compose_cpp(); }));
    }

    ui::Runtime& app() { return app_; }
    TextShaper& text() { return *text_.shaper(); }
    void show(Theme theme) {
        take(app_.update([&](ui::Change& change) { change.theme(text_.themed(std::move(theme))); }));
    }

private:
    // The files the view imports, which the C++ form loads itself: the one style module and an icon.
    static std::optional<std::string> app_sources(std::string_view file) {
        if (file == "icons/plus.svg") return read_file(UI_KIT_PLUS);
        if (file != app_styles) return std::nullopt;
        return read_file(UI_KIT_APP_STYLES);
    }
    std::string style(std::string_view name) const { return take(styles_.style_class(name)); }
    static constexpr const char* app_styles = "app-screen.style.kumihimo";

    ui::Element compose_cpp() const {
        const auto spacer = [](std::string id) { return ui::Box({}, {.id = std::move(id), .style = {.grow = 1.f}}); };
        const auto button = [this](std::string id, std::string label, std::string icon = {}) {
            return ui::Button(std::move(label), activate_, {.node = {.id = std::move(id)}, .icon = std::move(icon)});
        };
        const auto text = [this](std::string id, std::string value, std::string_view named) {
            return ui::Text(std::move(value), {.id = std::move(id), .classes = {style(named)}});
        };
        const auto muted = [this](std::string value) { return ui::Text(std::move(value)).classes({style("Muted")}); };

        std::vector<ui::Element> nav;
        for (const auto* link : {"Projects", "Activity", "Members", "Settings"})
            nav.push_back(text("nav-" + kebab(link), link, "Link"));
        std::vector<ui::Element> cards;
        const std::pair<const char*, const char*> projects[] = {
            {"Website", "Updated today"},  {"Mobile app", "Updated yesterday"}, {"Design system", "Updated this week"},
            {"Docs", "Updated last week"}, {"Analytics", "Updated last month"}, {"Archive", "Read only"}};
        for (const auto& [title, detail] : projects)
            cards.push_back(ui::Card({muted(detail)}, {.node = {.id = "card-" + std::to_string(cards.size() + 1)},
                                                       .title = ui::Value<std::string>(title)}));

        return ui::Column(
            {
                ui::Row({text("brand", "Atlas", "Brand"), spacer("header-spacer"), button("share", "Share"),
                         button("new-project", "New project", read_file(UI_KIT_PLUS))},
                        {.id = "header",
                         .classes = {style("Bar")},
                         .style = {.align = Align::center,
                                   .border = Edges{0, 0, 1, 0},
                                   .padding = Edges{12, 16, 12, 16},
                                   .gap = 8.f}}),
                ui::Row(
                    {
                        ui::Column(
                            std::move(nav),
                            {.id = "sidebar",
                             .classes = {style("Bar")},
                             .style = {.min_width = 200.f,
                                       .padding = Edges{12, 12, 12, 12},
                                       .gap = 4.f,
                                       .width_layouts = std::vector<WidthLayout>{{.at_least = 400,
                                                                                  .direction = FlexDirection::row,
                                                                                  .flex_wrap = FlexWrap::wrap,
                                                                                  .gap = 16.f}}}}),
                        ui::Column(
                            {
                                ui::Row({button("filter", "Filter"), button("sort", "Sort"), spacer("toolbar-spacer"),
                                         text("count", "6 projects", "Muted")},
                                        {.id = "toolbar",
                                         .style = {.flex_wrap = FlexWrap::wrap, .align = Align::baseline, .gap = 8.f}}),
                                ui::Grid(std::move(cards), {.id = "cards",
                                                            .style = {.grid_auto_rows = GridTrack{},
                                                                      .grid_fill_columns = GridTrack::fraction(1, 220),
                                                                      .column_gap = 16.f,
                                                                      .row_gap = 16.f}}),
                            },
                            {.id = "main",
                             .style = {.overflow = Overflow::scroll,
                                       .min_width = 0.f,
                                       .min_height = 0.f,
                                       .padding = Edges{16, 16, 16, 16},
                                       .gap = 16.f,
                                       .grow = 1.f,
                                       .shrink = 1.f}}),
                    },
                    {.id = "body",
                     .style = {.overflow = Overflow::clip,
                               .min_height = 0.f,
                               .grow = 1.f,
                               .shrink = 1.f,
                               .width_layouts =
                                   std::vector<WidthLayout>{{.below = 640, .direction = FlexDirection::column}}}}),
                ui::Row({text("synced", "Synced just now", "Muted"),
                         // The path ends with an ellipsis where the window is too narrow for it.
                         ui::Text("C:/projects/atlas/\xe3\x83\x87\xe3\x82\xb6\xe3\x82\xa4\xe3\x83\xb3/"
                                  "website/landing-page/hero-image.png",
                                  {.id = "location",
                                   .classes = {style("Muted")},
                                   .style = {.shrink = 1.f, .text_overflow = TextOverflow::ellipsis}}),
                         spacer("footer-spacer"), text("version", "v0.9", "Muted")},
                        {.id = "footer",
                         .classes = {style("Bar")},
                         .style = {.align = Align::center,
                                   .border = Edges{1, 0, 0, 0},
                                   .padding = Edges{8, 16, 8, 16},
                                   .gap = 8.f}}),
            },
            {.id = "app",
             .classes = {style("Screen")},
             .style = {.width = Dimension::percent(100), .height = Dimension::percent(100)}});
    }

    ScreenText text_;
    ui::LoadedView view_;
    ui::LoadedStyles styles_;
    StyleSheet sheet_;
    Theme theme_;
    ui::Runtime app_;
    ui::ViewScope names_;
    ui::CommandHandle activate_;
};

// The edges every widget is drawn with, one row per question a change to them raises: corner radii without and with a
// border, border widths, fractional positions, translucent and overlapping paint, shadows without softness, nested
// rounded clips, and ordinary widgets in their default look. The samples read the widget tokens' values and declare
// nothing about antialiasing, so they show what an application gets without asking.
class EdgeBoard {
public:
    static constexpr Size viewport{640, 756};
    // Device pixels per logical unit, in the order the bundle holds them.
    static constexpr float scales[] = {1, 1.25f, 1.5f, 2, 3};
    explicit EdgeBoard(bool dark, ScreenText text = {})
        : dark_(dark), text_(std::move(text)), theme_(text_.themed(dark ? dark_theme() : default_theme())),
          app_({.viewport = viewport, .text = text_.shaper(), .sheet = &sheet_, .theme = &theme_}),
          activate_(take(app_.command(ui::Command("ui_kit.activate", "Activate").run([](ui::Change&) {})))) {
        take(app_.mount([this] { return compose(); }));
    }

    ui::Runtime& app() { return app_; }
    TextShaper& text() { return *text_.shaper(); }
    void show(Theme theme) {
        take(app_.update([&](ui::Change& change) { change.theme(text_.themed(std::move(theme))); }));
    }

private:
    Color color(WidgetToken token) const {
        return std::get<Color>(dark_ ? dark_token_value(token) : default_token_value(token));
    }
    static Color faded(Color color, float alpha) {
        color.a *= alpha;
        return color;
    }
    // A 48 by 40 box, `offset` units right of and below a whole position of its cell.
    static ui::Element sample(std::string id, StyleDeclarations style, float offset = 0) {
        style.width = Dimension::points(48);
        style.height = Dimension::points(40);
        style.shrink = 0.f;
        style.margin = Edges{offset, 0, 0, offset};
        return ui::Box({ui::Box({}, {.id = std::move(id), .style = std::move(style)})},
                       {.style = {.width = Dimension::points(64), .height = Dimension::points(48), .shrink = 0.f}});
    }
    static ui::Element row(std::string heading, std::vector<ui::Element> samples) {
        return ui::Column({ui::Text(std::move(heading)), ui::Row(std::move(samples), {.style = {.gap = 8.f}})},
                          {.style = {.gap = 4.f}});
    }

    ui::Element compose() {
        const auto accent = color(WidgetToken::accent), control = color(WidgetToken::control),
                   edge = color(WidgetToken::border_strong), surface = color(WidgetToken::surface),
                   text = color(WidgetToken::text);
        const auto all = [](float width) { return Edges{width, width, width, width}; };

        std::vector<ui::Element> fills, bordered;
        for (const int radius : {0, 2, 4, 8, 16, 20}) { // 20 is half the height: a pill.
            fills.push_back(sample("fill-radius-" + std::to_string(radius),
                                   {.background = accent, .corner_radius = float(radius)}));
            bordered.push_back(sample(
                "border-radius-" + std::to_string(radius),
                {.border = all(1), .background = control, .border_color = edge, .corner_radius = float(radius)}));
        }
        fills.push_back(sample("fill-ellipse", {.background = accent, .background_shape = FillShape::ellipse}));

        // The last two leave no inner corner and no inner box.
        const std::tuple<const char*, Edges, float> widths[] = {{"border-half", all(.5f), 8.f},
                                                                {"border-1", all(1), 8.f},
                                                                {"border-2", all(2), 8.f},
                                                                {"border-4", all(4), 8.f},
                                                                {"border-unequal", {1, 4, 2, 8}, 8.f},
                                                                {"border-past-radius", all(10), 4.f},
                                                                {"border-past-box", all(20), 8.f}};
        std::vector<ui::Element> borders;
        for (const auto& [id, width, radius] : widths)
            borders.push_back(
                sample(id, {.border = width, .background = control, .border_color = accent, .corner_radius = radius}));

        std::vector<ui::Element> positions;
        for (const float radius : {0.f, 8.f})
            for (const int quarters : {1, 2, 3})
                positions.push_back(
                    sample((radius == 0 ? "square-at-" : "rounded-at-") + std::to_string(25 * quarters),
                           {.border = all(1), .background = control, .border_color = text, .corner_radius = radius},
                           quarters * .25f));
        const std::optional<Outline> ring = Outline{.width = 2, .offset = 1, .color = color(WidgetToken::focus)};
        for (const int quarters : {1, 2})
            positions.push_back(sample("ring-at-" + std::to_string(25 * quarters),
                                       {.border = all(1),
                                        .background = control,
                                        .border_color = accent,
                                        .corner_radius = 8.f,
                                        .outline = ring},
                                       quarters * .25f));

        std::vector<ui::Element> paint;
        paint.push_back(sample(
            "translucent-border",
            {.border = all(4), .background = control, .border_color = faded(accent, .5f), .corner_radius = 12.f}));
        paint.push_back(sample("translucent-both", {.border = all(4),
                                                    .background = faded(accent, .4f),
                                                    .border_color = faded(accent, .5f),
                                                    .corner_radius = 12.f}));
        paint.push_back(sample("border-only", {.border = all(1), .border_color = text, .corner_radius = 12.f}));
        // A light border around a dark fill, or the reverse, shows a fringe of the fill outside the border.
        paint.push_back(sample("contrast-border",
                               {.border = all(2), .background = text, .border_color = surface, .corner_radius = 12.f}));
        paint.push_back(sample("hard-shadow",
                               {.background = control,
                                .corner_radius = 12.f,
                                .box_shadow = std::optional<BoxShadow>{BoxShadow{.offset = {4, 4}, .color = edge}}}));
        paint.push_back(sample("inset-shadow", {.background = control,
                                                .corner_radius = 12.f,
                                                .box_shadow = std::optional<BoxShadow>{BoxShadow{
                                                    .offset = {4, 4}, .softness = 4, .color = edge, .inset = true}}}));
        paint.push_back(sample(
            "ring",
            {.border = all(1), .background = control, .border_color = accent, .corner_radius = 8.f, .outline = ring}));

        // A gradient spans the border box; around a round border, a conic one is a ring or the arc of a gauge.
        const auto text_muted = color(WidgetToken::text_muted);
        const auto track = color(WidgetToken::border);
        const std::vector<GradientStop> gauge{{0, accent}, {.7f, accent}, {.7f, track}, {1, track}};
        const auto gradient_border = [&](const char* id, float width, float radius, Gradient gradient) {
            return sample(id, {.border = all(width),
                               .background = control,
                               .corner_radius = radius,
                               .border_gradient = std::optional<Gradient>{std::move(gradient)}});
        };
        std::vector<ui::Element> gradients;
        gradients.push_back(gradient_border("gradient-square", 2, 0, LinearGradient{{0, 0}, {1, 1}, accent, track}));
        gradients.push_back(gradient_border("gradient-rounded", 2, 12, LinearGradient{{0, 0}, {1, 1}, accent, track}));
        gradients.push_back(
            gradient_border("gradient-fading", 4, 12, LinearGradient{{0, 0}, {0, 1}, text, faded(text, 0)}));
        gradients.push_back(gradient_border(
            "gradient-radial", 4, 12,
            RadialGradient{.center = {0, 0}, .radius = {1, 1}, .start_color = accent, .end_color = text_muted}));
        gradients.push_back(
            gradient_border("gradient-ring", 4, 20, ConicGradient{.stops = {{0, accent}, {.5f, track}, {1, accent}}}));
        gradients.push_back(gradient_border("gradient-gauge", 5, 20, ConicGradient{.stops = gauge}));

        // An outline's gradient spans its outer rectangle.
        gradients.push_back(sample(
            "gradient-outline",
            {.border = all(1),
             .background = control,
             .border_color = edge,
             .corner_radius = 8.f,
             .outline =
                 Outline{.width = 2,
                         .offset = 1,
                         .gradient = ConicGradient{.stops = {{0, accent}, {.5f, faded(accent, 0)}, {1, accent}}}}}));

        // Boxes that share an edge: a clip filled by its child, a clip inside a clip of the same shape, and siblings.
        const StyleDeclarations clip{.overflow = Overflow::clip,
                                     .width = Dimension::points(96),
                                     .height = Dimension::points(48),
                                     .shrink = 0.f,
                                     .background = control,
                                     .corner_radius = 16.f,
                                     .clip_shape = ClipShape::background};
        const auto filled = [&](std::string id) {
            return ui::Box({}, {.id = std::move(id), .style = {.height = Dimension::points(48), .background = accent}});
        };
        auto bordered_clip = clip;
        bordered_clip.border = all(2);
        bordered_clip.border_color = text;
        std::vector<ui::Element> shared;
        shared.push_back(ui::Box({filled("clip-fill")}, {.id = "clip", .style = clip}));
        shared.push_back(ui::Box({ui::Box({filled("clip-nested-fill")}, {.id = "clip-inner", .style = clip})},
                                 {.id = "clip-outer", .style = clip}));
        shared.push_back(ui::Box({filled("clip-bordered-fill")}, {.id = "clip-bordered", .style = bordered_clip}));
        const auto overlapped = [&](std::string id, float left) {
            return ui::Box({}, {.id = std::move(id),
                                .style = {.width = Dimension::points(56),
                                          .height = Dimension::points(40),
                                          .margin = Edges{0, 0, 0, left},
                                          .shrink = 0.f,
                                          .background = faded(accent, .5f),
                                          .corner_radius = 12.f}});
        };
        shared.push_back(ui::Stack({overlapped("overlap-below", 0), overlapped("overlap-above", 28)},
                                   {.style = {.width = Dimension::points(84), .shrink = 0.f}}));
        // A mask fades, a color matrix recolors and a blur softens a box and what it holds as one group: the fill never
        // shows through the bar across it.
        const Color opaque{0, 0, 0, 1}, gone{0, 0, 0, 0};
        const auto grouped = [&](const char* id, std::optional<Gradient> mask, std::optional<ColorMatrix> matrix = {},
                                 float blur = 0) {
            return ui::Box({ui::Box({}, {.style = {.height = Dimension::points(16), .background = text}})},
                           {.id = id,
                            .style = {.justify = Justify::center,
                                      .width = Dimension::points(44),
                                      .height = Dimension::points(48),
                                      .shrink = 0.f,
                                      .background = accent,
                                      .corner_radius = 16.f,
                                      .blur = blur,
                                      .mask = std::move(mask),
                                      .color_matrix = matrix}});
        };
        shared.push_back(grouped("mask-linear", LinearGradient{{0, 0}, {1, 0}, opaque, gone}));
        shared.push_back(grouped("mask-radial", RadialGradient{.start_color = opaque, .end_color = gone}));
        shared.push_back(grouped("matrix-gray", {}, ColorMatrix::saturation(0)));
        shared.push_back(grouped("blur", {}, {}, 4));

        const std::string act = activate_.id();
        auto controls =
            ui::Row({ui::Column({ui::Button("Focused", act).id("edge-button-focused"),
                                 ui::Button("Button", act).id("edge-button")},
                                {.style = {.width = Dimension::points(100), .gap = 8.f}}),
                     ui::Column({ui::TextInput("Name", take(app_.text_edit_state("Kumihimo")), act,
                                               {.node = {.id = "edge-text-input"}}),
                                 ui::Slider("Volume", 40, {0, 100, 1}, act, {.node = {.id = "edge-slider"}})},
                                {.style = {.width = Dimension::points(200), .gap = 8.f}}),
                     ui::Column({ui::Checkbox("Checked", true, act, {.node = {.id = "edge-checkbox"}}),
                                 ui::Switch("On", true, act, {.node = {.id = "edge-switch"}}),
                                 ui::Switch("Off", false, act, {.node = {.id = "edge-switch-off"}})},
                                {.style = {.gap = 8.f}}),
                     ui::RadioGroup("Quality", std::string("final"), {{"draft", "Draft", act}, {"final", "Final", act}},
                                    {.node = {.id = "edge-radio-group"}}),
                     ui::Card({ui::Text("Card")}, {.node = {.id = "edge-card"}})},
                    {.style = {.align = Align::start, .gap = 16.f}});

        return ui::Column({row("Fill radii", std::move(fills)), row("Border radii", std::move(bordered)),
                           row("Border widths", std::move(borders)),
                           row("Quarter, half and three-quarter unit positions", std::move(positions)),
                           row("Translucent paint, shadows and a ring", std::move(paint)),
                           row("Gradient borders and an outline", std::move(gradients)),
                           row("Clips, overlaps and layer effects", std::move(shared)), std::move(controls)},
                          {.id = "edge-board",
                           .style = {.width = Dimension::percent(100),
                                     .height = Dimension::percent(100),
                                     .padding = Edges{16, 16, 16, 16},
                                     .gap = 12.f,
                                     .background = color(WidgetToken::canvas),
                                     .color = text}});
    }

    bool dark_;
    ScreenText text_;
    StyleSheet sheet_;
    Theme theme_;
    ui::Runtime app_;
    ui::CommandHandle activate_;
};

// The window sizes the application screen is checked and recorded at, each a snapshot scenario.
struct AppSize {
    std::string_view name;
    std::string_view summary;
    Size viewport;
    std::size_t columns; // The card grid's columns at this size.
};
constexpr AppSize app_sizes[] = {
    {"app-narrow",
     "The application screen in a narrow window: the sidebar's links in a row above one column of cards",
     {480, 800},
     1},
    {"app-medium", "The application screen in a medium window: the sidebar beside two columns of cards", {800, 700}, 2},
    {"app-wide", "The application screen in a wide window: the sidebar beside four columns of cards", {1280, 800}, 4},
};

// The edge board's scenarios, each a bundle with one generation per scale.
struct EdgeScenario {
    std::string_view name;
    std::string_view summary;
    bool dark;
};
constexpr EdgeScenario edge_scenarios[] = {
    {"edges", "Rounded, thin and translucent edges at scales 1, 1.25, 1.5, 2 and 3 in the default theme", false},
    {"edges-dark", "The same edges and scales in the dark theme", true},
};

// A named snapshot scenario: what it does to the screen after launch, before the bundle records it.
struct Scenario {
    std::string_view name;
    std::string_view summary;
    void (*run)(Kit&);
};
// A theme of themes.kumihimo, by name.
Theme authored_theme(std::string_view name) {
    static const auto themes = take(ui::LoadedStyles::parse(read_file(UI_KIT_THEMES), "themes.kumihimo"));
    return take(themes.theme(name));
}
constexpr Scenario scenarios[] = {
    {"baseline", "Launch state without a theme: every widget look falls back to the default values", [](Kit&) {}},
    {"dark", "The dark theme: the same widget looks and frame reading the dark token values",
     [](Kit& kit) { kit.show(dark_theme()); }},
    {"brand", "A brand theme over the default one: a teal accent and focus and rounder controls",
     [](Kit& kit) { kit.show(authored_theme("Brand")); }},
    {"brand-dark", "The brand theme in its dark appearance, over the dark palette",
     [](Kit& kit) { kit.show(authored_theme("BrandDark")); }},
    {"states", "Button states in the default theme: Cancel hovered, Add pressed and Save focused",
     [](Kit& kit) {
         auto& app = kit.app();
         std::int64_t time = 0;
         const auto send = [&](auto data) {
             take(app.dispatch({std::chrono::microseconds(++time), std::move(data)}, CommandSource::pointer));
         };
         send(PointerDown{{2}, center(app, "toolbar-add")});
         take(app.update([](ui::Change& change) { change.focus("button"); }));
         send(PointerMove{{1}, center(app, "button-cancel")});
     }},
    {"rows",
     "Collection rows in the default theme: the ListView's Overlay row hovered below the selected Normal row, and "
     "the TreeView's selected Cube row focused",
     [](Kit& kit) {
         auto& app = kit.app();
         take(app.update([](ui::Change& change) { change.focus("tree-view-item-cube"); }));
         take(app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, center(app, "list-view-item-overlay")}},
                           CommandSource::pointer));
     }},
    {"overlays",
     "Anchored and floating overlays open: the File menu, a Popup, a Tooltip, a Menu, a ContextMenu, a DragPreview "
     "and a Portal",
     [](Kit& kit) { kit.open("overlays", center(kit.app(), "tree-table"), center(kit.app(), "virtual-list-view")); }},
    {"choices",
     "Choice lists open: the expanded Dropdown, the ComboBox and SearchableComboBox lists with their chosen options "
     "checked, and the File menu's Open Recent submenu",
     [](Kit& kit) { kit.open("choices"); }},
    {"modal", "A Modal over the screen: a progress card on the scrim", [](Kit& kit) { kit.open("modal"); }},
    {"dialog", "A Dialog over the screen: a title, a message and two buttons", [](Kit& kit) { kit.open("dialog"); }},
    {"panel", "A FloatingPanel over the screen, dragged by its header: a title, a close button and a scrolling body",
     [](Kit& kit) {
         kit.open("panel");
         auto& app = kit.app();
         const auto from = center(app, "floating-panel-title");
         const Point to{from.x - 240, from.y + 120};
         take(app.dispatch({std::chrono::microseconds(1), PointerDown{{1}, from}}, CommandSource::pointer));
         take(app.dispatch({std::chrono::microseconds(2), PointerMove{{1}, to}}, CommandSource::pointer));
         take(app.dispatch({std::chrono::microseconds(3), PointerUp{{1}, to}}, CommandSource::pointer));
     }},
    {"palette", "A CommandPalette over the screen: a search field, categories, shortcuts and an active row",
     [](Kit& kit) { kit.open("palette"); }},
};

// The author IDs on a scenario's screen; the scenario named "" is the launch screen.
std::set<std::string> screen_ids(std::string_view name) {
    Kit kit;
    for (const auto& scenario : scenarios)
        if (scenario.name == name) scenario.run(kit);
    std::set<std::string> ids;
    for (const auto& element : kit.app().inspection().elements)
        if (element.id) ids.insert(*element.id);
    return ids;
}

// Every control the person can focus shows it: focusing it changes a resolved style, in the default and the dark
// theme, on the launch screen and on each scenario's screen for the controls the scenario adds.
int check_focus() {
    std::size_t count = 0;
    for (const auto* name : {"default", "dark"}) {
        std::set<std::string> checked;
        count = 0;
        for (const auto& scenario : scenarios) {
            // A fresh screen, on which nothing has focus yet.
            Kit kit;
            auto& app = kit.app();
            scenario.run(kit);
            if (std::string_view(name) == "dark") kit.show(dark_theme());
            std::vector<std::string> ids;
            for (const auto& node : take(build_semantic_tree(app.presentation().semantic())).nodes)
                if (node.focusable && node.id && checked.insert(*node.id).second) ids.push_back(*node.id);
            count += ids.size();
            // A style that focus changes on the control or inside it; scrolling it into view changes no style.
            const auto styles = [&] {
                std::vector<ResolvedStyle> all;
                for (const auto& element : app.inspection().elements) all.push_back(element.style);
                return all;
            };
            const auto rest = styles();
            // A control the scenario focused, such as an opened menu's first item, is checked against focus on
            // another control instead.
            const auto opened = app.focused();
            std::vector<std::string> unseen;
            const auto focus = [&](const std::string& id) {
                take(app.update([&](ui::Change& change) { change.focus(id); }));
            };
            for (const auto& id : ids) {
                focus(id);
                if (id != opened && styles() == rest) unseen.push_back(id);
            }
            if (opened && std::find(ids.begin(), ids.end(), *opened) != ids.end() && ids.back() != *opened) {
                const auto elsewhere = styles();
                focus(*opened);
                if (styles() == elsewhere) unseen.push_back(*opened);
            }
            std::string list;
            for (const auto& id : unseen) list += " " + id;
            require(unseen.empty(), "Focus is not visible in the " + std::string(name) + " theme on the " +
                                        std::string(scenario.name) + " screen on:" + list);
        }
    }
    std::cout << "UI Kit: " << count << " focusable controls show focus in both themes.\n";
    return 0;
}

// Every schema kind is on the launch screen or its overlay's, and every C++-only widget on its screen, under its
// kebab-case ID.
int check_inventory() {
    const auto ids = screen_ids("");
    std::size_t kinds = 0;
    for (const auto& widget : ui::view_widgets()) {
        const auto overlay = std::ranges::find(view_overlays, widget.kind, &CppWidget::name);
        require((overlay == std::end(view_overlays) ? ids : screen_ids(overlay->scenario)).contains(kebab(widget.kind)),
                "The UI Kit view shows no " + std::string(widget.kind) + ": add a sample with the ID \"" +
                    kebab(widget.kind) + "\" to ui-kit.kumihimo");
        ++kinds;
    }
    std::cout << "UI Kit: " << kinds << " view widget kinds shown.\n";
    std::cout << "C++-only widgets:\n";
    for (const auto& widget : cpp_widgets) {
        require(!ui::find_view_widget(widget.name),
                std::string(widget.name) + " is a view widget kind; remove it from the C++-only table");
        require(widget.scenario.empty() || std::any_of(std::begin(scenarios), std::end(scenarios),
                                                       [&](const Scenario& s) { return s.name == widget.scenario; }),
                std::string(widget.name) + " names no snapshot scenario '" + std::string(widget.scenario) + "'");
        const auto where = widget.scenario.empty() ? std::string("the launch screen")
                                                   : "the " + std::string(widget.scenario) + " scenario";
        require((widget.scenario.empty() ? ids : screen_ids(widget.scenario)).contains(kebab(widget.name)),
                "The UI Kit shows no " + std::string(widget.name) + " under the ID \"" + kebab(widget.name) + "\" on " +
                    where);
        std::cout << "  " << widget.name << ": " << where << '\n';
    }
    std::cout << "UI Kit: all " << std::size(cpp_widgets) << " C++-only widgets shown.\n";
    return check_focus();
}

// Each element's author ID and border box, in tree order.
std::vector<std::pair<std::string, Rect>> boxes(ui::Runtime& app) {
    std::vector<std::pair<std::string, Rect>> all;
    for (const auto& element : app.inspection().elements)
        if (element.id && element.geometry) all.emplace_back(*element.id, element.geometry->border_box);
    return all;
}
Rect box(const std::vector<std::pair<std::string, Rect>>& all, std::string_view id) {
    for (const auto& [name, rect] : all)
        if (name == id) return rect;
    throw std::runtime_error("The application screen shows no " + std::string(id));
}

// The application screen gives the same geometry from the view and from C++ at each window size, and keeps a usable
// arrangement there: the sidebar beside the main area or, when narrow, above it, the cards in as many columns as the
// size names, the header at the top, the footer at the bottom and nothing wider than the window. One view runtime is
// resized through the sizes, so the screen rearranges without the host recomputing anything.
int check_app_screen() {
    AppScreen resized(app_sizes[std::size(app_sizes) - 1].viewport, AppScreen::Source::view);
    for (auto size = std::rbegin(app_sizes); size != std::rend(app_sizes); ++size) {
        const auto where = " at the " + std::string(size->name) + " size";
        const auto& viewport = size->viewport;
        take(resized.app().resize(viewport));
        AppScreen view(viewport, AppScreen::Source::view), cpp(viewport, AppScreen::Source::cpp);
        const auto all = boxes(view.app());
        require(all == boxes(cpp.app()), "The application screen's view and C++ disagree in geometry" + where);
        const auto painted = view.app().presentation(), twin = cpp.app().presentation();
        require(std::equal(painted.styles.begin(), painted.styles.end(), twin.styles.begin(), twin.styles.end()),
                "The application screen's view and C++ disagree in styles" + where);
        require(all == boxes(resized.app()), "The resized application screen differs from a fresh one" + where);

        constexpr float tolerance = .5f;
        for (const auto& [id, rect] : all)
            require(rect.origin.x >= -tolerance && rect.origin.x + rect.size.width <= viewport.width + tolerance,
                    id + " is wider than the window" + where);
        const auto header = box(all, "header"), footer = box(all, "footer"), sidebar = box(all, "sidebar"),
                   main = box(all, "main");
        require(header.origin.y == 0, "The header is not at the top" + where);
        require(std::abs(footer.origin.y + footer.size.height - viewport.height) <= tolerance,
                "The footer is not at the bottom" + where);
        if (viewport.width < 640) {
            require(sidebar.origin.y + sidebar.size.height <= main.origin.y + tolerance,
                    "The sidebar is not above the main area" + where);
            require(box(all, "nav-projects").origin.y == box(all, "nav-settings").origin.y,
                    "The sidebar's links are not in a row" + where);
        } else {
            require(sidebar.origin.x + sidebar.size.width <= main.origin.x + tolerance,
                    "The sidebar is not beside the main area" + where);
            require(sidebar.size.width == 200, "The sidebar is not 200 units wide" + where);
        }
        std::set<float> columns;
        for (int card = 1; card <= 6; ++card) columns.insert(box(all, "card-" + std::to_string(card)).origin.x);
        require(columns.size() == size->columns, "The cards are in " + std::to_string(columns.size()) +
                                                     " columns, not " + std::to_string(size->columns) + where);
        std::cout << "UI Kit: the application screen at " << viewport.width << "x" << viewport.height << " ("
                  << size->name << ") matches C++ in the styles and geometry of all " << all.size() << " boxes, with "
                  << columns.size() << " card column" << (columns.size() == 1 ? "" : "s") << ".\n";
    }
    return 0;
}

// Switching the running application screen between the authored themes, and back, restyles the view and the C++ form
// alike and moves no box.
int check_themes() {
    const auto& viewport = std::begin(app_sizes)->viewport;
    AppScreen view(viewport, AppScreen::Source::view), cpp(viewport, AppScreen::Source::cpp);
    const auto placed = boxes(view.app());
    std::vector<std::vector<ResolvedStyle>> looks;
    for (const auto* name : {"Brand", "BrandDark", "Brand"}) {
        for (auto* screen : {&view, &cpp}) screen->show(authored_theme(name));
        const auto painted = view.app().presentation(), twin = cpp.app().presentation();
        require(std::equal(painted.styles.begin(), painted.styles.end(), twin.styles.begin(), twin.styles.end()),
                "The application screen's view and C++ disagree in the " + std::string(name) + " theme");
        require(boxes(view.app()) == placed && boxes(cpp.app()) == placed,
                "The " + std::string(name) + " theme moves a box of the application screen");
        looks.emplace_back(painted.styles.begin(), painted.styles.end());
    }
    require(looks[0] != looks[1] && looks[0] == looks[2], "The authored themes do not switch back and forth");
    std::cout << "UI Kit: the application screen switches between the themes of themes.kumihimo alike in both forms.\n";
    return 0;
}

// Every snapshot scenario's name and summary: the gallery's, the application screen's sizes, then the edge board's.
std::vector<std::pair<std::string_view, std::string_view>> snapshot_scenarios() {
    std::vector<std::pair<std::string_view, std::string_view>> all;
    for (const auto& known : scenarios) all.emplace_back(known.name, known.summary);
    for (const auto& known : app_sizes) all.emplace_back(known.name, known.summary);
    for (const auto& known : edge_scenarios) all.emplace_back(known.name, known.summary);
    return all;
}
void list_scenarios() {
    for (const auto& [name, summary] : snapshot_scenarios()) std::cerr << "  " << name << ": " << summary << '\n';
}

// Writes a scenario's screen, named in snapshot_scenarios(), as a snapshot bundle.
int snapshot(std::string_view name, const std::string& directory, const reference_fonts::Fonts* fonts) {
    const auto scenario = std::find_if(std::begin(scenarios), std::end(scenarios),
                                       [&](const Scenario& candidate) { return candidate.name == name; });
    const auto size = std::find_if(std::begin(app_sizes), std::end(app_sizes),
                                   [&](const AppSize& candidate) { return candidate.name == name; });
    const auto edges = std::find_if(std::begin(edge_scenarios), std::end(edge_scenarios),
                                    [&](const EdgeScenario& candidate) { return candidate.name == name; });
    if (scenario == std::end(scenarios) && size == std::end(app_sizes) && edges == std::end(edge_scenarios)) {
        std::cerr << "Unknown UI Kit scenario '" << name << "'. Scenarios:\n";
        list_scenarios();
        return 2;
    }
    const ScreenText real(fonts);
    std::optional<Kit> kit;
    std::optional<AppScreen> screen;
    std::optional<EdgeBoard> board;
    if (scenario != std::end(scenarios))
        kit.emplace(nullptr, real);
    else if (size != std::end(app_sizes))
        screen.emplace(size->viewport, AppScreen::Source::view, real);
    else
        board.emplace(edges->dark, real);
    auto& app = kit ? kit->app() : screen ? screen->app() : board->app();
    auto& text = kit ? kit->text() : screen ? screen->text() : board->text();
    const auto recording_errors = app.record();
    require(recording_errors.empty(), "The UI Kit could not start recording");
    if (kit) scenario->run(*kit);
    if (board) take(app.update([](ui::Change& change) { change.focus("edge-button-focused"); }));
    auto recording = take(app.stop_recording());
    if (fonts) recording.environment.text = fonts->declared;
    // The board was recorded at the first scale; each step presents the same screen at the next.
    if (board)
        for (const float scale : std::span(EdgeBoard::scales).subspan(1)) recording.steps.push_back(ReplayScale{scale});
#ifdef _WIN32
    // Readable fixed-cell coverage for the placeholder glyphs from installed Windows fonts; images depend on them.
    settings_native::Glyphs cells;
    const std::string glyph_identity = "win32-gdi-fixed-cell";
#else
    struct Marks final : GlyphRasterizer {
        std::uint64_t face_revision(FontId) const override { return 1; }
        Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override {
            return {GlyphBitmap{4, 6, 0, 6, std::vector<std::uint8_t>(24, 255)}, {}};
        }
    } cells;
    const std::string glyph_identity = "synthetic-fixture";
#endif
    GlyphCache cache(fonts ? *fonts->rasterizer : static_cast<GlyphRasterizer&>(cells));
    CpuFrameCapture frames(&cache);
    const auto run = take(run_offscreen({&recording, &text, frames.backend(), &frames}));
    if (fonts)
        for (const auto& generation : run.output.generations) reference_fonts::require_glyphs(generation.paint);
    SnapshotOptions options{.producer = "kumihimo_ui_kit",
                            .scenario = std::string(name),
                            .text_service = fonts ? fonts->service : std::nullopt,
                            .font_backend = fonts ? std::optional(fonts->backend) : std::nullopt,
                            .glyphs = fonts ? fonts->glyphs : glyph_identity};
    if (board) { // One generation per scale: the last ones.
        const auto count = std::size(EdgeBoard::scales);
        require(run.output.generations.size() >= count, "The edge board did not present every scale");
        options.generations.resize(count);
        std::iota(options.generations.begin(), options.generations.end(), run.output.generations.size() - count);
        for (std::size_t i = 0; i < count; ++i)
            require(run.output.generations[options.generations[i]].device_scale == EdgeBoard::scales[i],
                    "The edge board's generations are not in the order of its scales");
    }
    const auto bundle = take(build_snapshot_bundle(recording, run, options));
    if (const auto written = write_snapshot_bundle(bundle, directory); !written.empty())
        (void)take(Result<int>{std::nullopt, written});
    std::cout << "UI Kit snapshot '" << name << "' written to " << directory << ":\n";
    for (const auto& file : bundle.files) std::cout << "  " << file.path << '\n';
    return 0;
}

// Fails unless the registered names are exactly the scenario table, so no scenario drops out of CTest.
int scenarios_registered(std::span<char* const> names) {
    const auto known = snapshot_scenarios();
    std::set<std::string_view> registered;
    for (const std::string_view name : names) {
        require(registered.insert(name).second, "Snapshot scenario '" + std::string(name) + "' is registered twice");
        require(std::any_of(known.begin(), known.end(), [&](const auto& scenario) { return scenario.first == name; }),
                "Unknown snapshot scenario '" + std::string(name) + "'");
    }
    for (const auto& [name, summary] : known)
        require(registered.contains(name), "Snapshot scenario '" + std::string(name) + "' is not registered");
    std::cout << "All " << known.size() << " UI Kit snapshot scenarios are registered.\n";
    return 0;
}

int usage() {
    std::cerr << "Usage: kumihimo_ui_kit [--snapshot <scenario> <directory> [--fonts <builtin | profile>] |\n"
                 "                        --snapshot-scenarios <scenario>...]\n"
                 "Without arguments, checks that the screen shows every widget kind kumihimo_view schema lists and\n"
                 "every C++-only widget, an overlay on the screen of the scenario that opens it, and that every\n"
                 "focusable control shows focus; then that the application screen gives the same geometry from\n"
                 "app-screen.kumihimo and from C++ at a narrow, a medium and a wide window, and keeps a usable\n"
                 "arrangement at each, and that both forms switch alike between the themes of themes.kumihimo.\n"
                 "--snapshot writes the scenario's screen as a snapshot bundle in the directory; --fonts measures and\n"
                 "draws its text with the pinned real fonts instead of the placeholder. profile needs a build with\n"
                 "KUMIHIMO_BUILD_FONTS=ON.\n"
                 "--snapshot-scenarios fails unless the names are exactly the scenarios it knows.\n"
                 "Scenarios:\n";
    list_scenarios();
    return 2;
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            if (const int status = check_inventory()) return status;
            if (const int status = check_app_screen()) return status;
            return check_themes();
        }
        if (argc == 4 && std::string_view(argv[1]) == "--snapshot") return snapshot(argv[2], argv[3], nullptr);
        if (argc == 6 && std::string_view(argv[1]) == "--snapshot" && std::string_view(argv[4]) == "--fonts") {
            const auto fonts = reference_fonts::load(argv[5]);
            return snapshot(argv[2], argv[3], &fonts);
        }
        if (argc >= 3 && std::string_view(argv[1]) == "--snapshot-scenarios")
            return scenarios_registered({argv + 2, static_cast<std::size_t>(argc - 2)});
        return usage();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
#endif
