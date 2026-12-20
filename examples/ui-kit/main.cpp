// The UI Kit reference application: every widget in the default look on one screen. ui-kit.kumihimo shows each
// widget kind that `kumihimo_view schema` lists; the cards below it show the C++-only widgets, composed with the
// same runtime and the view's card styles. Without arguments it checks the inventory against the schema and this
// file's C++-only table; --snapshot writes a named scenario as a snapshot bundle, without a window.
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/ui/view_schema.hpp>
#include <kumihimo/semantics/semantics.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/inspection/offscreen_runner.hpp>
#include <kumihimo/snapshot/snapshot_bundle.hpp>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#include "../settings-starter/native_win32.hpp"
#endif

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
    {"SearchBox", {}},
    {"FilePathInput", {}},
    {"SearchableComboBox", {}},
    {"ListView", {}},
    {"TreeView", {}},
    {"VirtualListView", {}},
    {"VirtualTreeView", {}},
    {"DataGrid", {}},
    {"TreeTable", {}},
    {"PropertyGrid", {}},
    {"Toolbar", {}},
    {"MenuBar", {}},
    {"Breadcrumb", {}},
    {"StatusBar", {}},
    {"ProgressBar", {}},
    {"Spinner", {}},
    {"ToastStack", {}},
    {"DockSpace", {}},
    {"Popup", "overlays"},
    {"Tooltip", "overlays"},
    {"Menu", "overlays"},
    {"ContextMenu", "overlays"},
    {"DragPreview", "overlays"},
    {"Portal", "overlays"},
    {"Modal", "modal"},
    {"Dialog", "dialog"},
    {"CommandPalette", "palette"},
};

constexpr Size viewport{1360, 1500};

std::string read_view() {
    std::ifstream file(UI_KIT_VIEW, std::ios::binary);
    require(bool(file), "Cannot read " UI_KIT_VIEW);
    std::ostringstream source;
    source << file.rdbuf();
    return source.str();
}

// One runtime showing the whole screen: the loaded view, then the C++-only cards, under the view's Kit canvas.
class Kit {
public:
    // The view's styles resolve after the runtime's sheet, so the C++ cards can use its classes too.
    Kit()
        : view_(take(ui::Runtime::load_view(read_view(), "ui-kit.kumihimo"))), sheet_(take(view_.sheet())),
          app_({.viewport = viewport, .text = &text_, .sheet = &sheet_}),
          // Every control's action: the screen shows the look, so its commands change nothing.
          activate_(take(app_.command(ui::Command("ui_kit.activate", "Activate").run([](ui::Change&) {})))),
          scroll_(take(app_.command(ui::Command("ui_kit.scroll", "Scroll").run([](ui::Change&) {})))),
          notes_(app_.state("notes",
                            take(app_.text_edit_state("A declarative,\nGPU-native UI runtime.", TextLines::multiple)))),
          search_(app_.state("search", take(app_.text_edit_state("")))), overlay_(app_.state("overlay", std::string())),
          context_(app_.state("context_at", Point{})), drag_(app_.state("drag_at", Point{})) {
        names_.command(activate_).command(scroll_);
        names_.scroll_boxes([this](std::string_view id) { return app_.scroll(id); });
        bind_view_states();
        names_.list("table_rows", ui::Value<std::vector<ui::ViewRecord>>(
                                      std::vector<ui::ViewRecord>{{{"name", "hero.png"s}, {"kind", "Image"s}},
                                                                  {{"name", "theme.kumihimo"s}, {"kind", "View"s}},
                                                                  {{"name", "aurora.slang"s}, {"kind", "Shader"s}}}));
        names_.data("frames", ui::Value<std::vector<ui::PlotSeries>>(std::vector<ui::PlotSeries>{
                                  {"update", "Update", {4, 5, 4.5, 6, 5, 7, 5.5, 6}},
                                  {"render", "Render", {9, 10, 8, 11, 12, 10, 9, 11}, Color{.85f, .45f, .2f, 1}}}));
        take(app_.mount([this] { return compose(); }));
    }

    ui::Runtime& app() { return app_; }
    TextShaper& text() { return text_; }
    // Opens the named overlays: "overlays" for the anchored and floating ones, at most one of which is a menu at
    // a position, "choices" for the choice lists and a submenu, or "modal", "dialog" or "palette" for the one Modal
    // a document can hold. A Popup's anchor and a pointer are positions on the accepted screen, so the overlays open
    // after it is laid out.
    void open(std::string overlays, Point context = {}, Point drag = {}) {
        take(app_.update([&](ui::Change& change) {
            const bool choices = overlays == "choices";
            change.set(theme_open_, choices);
            change.set(density_open_, choices);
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
        state("quality", std::string("final"));
        state("tint", HsvColor{245, .6, .85});
        state("tint_open", false);
        state("sidebar", 120.f);
        state("upper", 44.f);
    }

    ui::Element card(std::string id, std::string heading, std::vector<ui::Element> children) const {
        children.insert(children.begin(), ui::Text(std::move(heading)).classes({"Heading"}));
        return ui::Column(std::move(children)).id(std::move(id)).classes({"Card"});
    }
    static ui::Element lane(std::string id, std::vector<ui::Element> cards) {
        return ui::Column(std::move(cards)).id(std::move(id)).classes({"Lane"});
    }

    ui::Element compose() {
        const std::string act = activate_.id();
        const auto shown = overlay_.read();
        auto view = take(view_.compose(names_));
        const bool choices = shown == "choices";
        auto menus =
            ui::MenuBar("Application",
                        {{"file",
                          "File",
                          act,
                          {{"new", "New", act},
                           {"open", "Open", act},
                           {"recent",
                            "Open Recent",
                            act,
                            false,
                            {{"scene", "scene.kumihimo", act}, {"kit", "ui-kit.kumihimo", act}}}}},
                         {"edit", "Edit", act, {{"undo", "Undo", act}}},
                         {"view", "View", act, {{"tokens", "Tokens", act}}}},
                        {.node = {.id = "menu-bar"},
                         .open = shown == "overlays" || choices ? std::optional<std::string>("file") : std::nullopt,
                         .submenus = choices ? std::vector<std::string>{"recent"} : std::vector<std::string>{}});
        auto searchable = ui::SearchableComboBox(
            "Font", take(app_.text_edit_state("Inter")), "inter",
            {{"inter", "Inter", act}, {"noto", "Noto Sans CJK", act}, {"mono", "JetBrains Mono", act}}, {act, act},
            {.node = {.id = "searchable-combo-box"},
             .open = choices,
             .active = choices ? std::optional<std::string>("inter") : std::nullopt,
             .placeholder = "Choose a font"});
        const std::vector<ui::TreeItem> tree{
            {"scene", "Scene", act, act, true, false, {{"cube", "Cube", act}, {"light", "Light", act}}},
            {"assets", "Assets", act}};
        std::vector<ui::ListItem> many;
        for (int i = 1; i <= 40; ++i) many.push_back({"item" + std::to_string(i), "Item " + std::to_string(i), act});
        const ui::VirtualWindow window{.item_extent = 22, .viewport = 88};
        const std::vector<ui::TableColumn> columns{{"name", "Name"}, {"value", "Value"}};
        const DockLayout dock{dock_split("root", DockAxis::horizontal, 110, dock_stack("left", {"scene"}, "scene"),
                                         dock_stack("right", {"properties", "log"}, "properties"))};

        std::vector<ui::Element> cpp{
            ui::Text("C++-only widgets: written with the C++ authoring API").classes({"Heading"}),
            ui::Row(
                {
                    lane(
                        "lane-text",
                        {card("card-labels", "Labels and text",
                              {ui::Label("Notes", "text-editor").id("label"),
                               ui::RichText({ui::RichSpan{"Rich text mixes "}, ui::Strong("bold runs"),
                                             ui::RichSpan{" and "}, ui::RichLink{"docs", "links", act}},
                                            {.node = {.id = "rich-text"}}),
                               ui::HorizontalSeparator().id("horizontal-separator"),
                               ui::Row({ui::Text("Left"), ui::Spacer().id("spacer"),
                                        ui::VerticalSeparator().id("vertical-separator").height(20), ui::Text("Right")})
                                   .classes({"Inline"})}),
                         card("card-editing", "Editing",
                              {ui::TextEditor("Notes", ui::bind(notes_), {.node = {.id = "text-editor"}}),
                               ui::SearchBox("Search", ui::bind(search_),
                                             {.node = {.id = "search-box"}, .placeholder = "Search..."}),
                               ui::FilePathInput("Output", take(app_.text_edit_state("C:/kumihimo/out.png")),
                                                 {act, act}, {.node = {.id = "file-path-input"}}),
                               std::move(searchable.field)})}),
                    lane("lane-collections",
                         {card("card-lists", "Lists and trees",
                               {ui::ListView("Layers", std::string("normal"),
                                             {{"normal", "Normal", act}, {"overlay", "Overlay", act}},
                                             {.node = {.id = "list-view"}}),
                                ui::TreeView("Scene", std::string("cube"), tree, {.node = {.id = "tree-view"}})}),
                          card("card-virtual", "Virtual collections",
                               {ui::VirtualListView(
                                    "Items", std::string("item2"), many,
                                    {.node = {.id = "virtual-list-view", .style = {.height = Dimension::points(88)}},
                                     .window = window}),
                                ui::VirtualTreeView(
                                    "Scene", std::string("light"), tree,
                                    {.node = {.id = "virtual-tree-view", .style = {.height = Dimension::points(88)}},
                                     .window = window})})}),
                    lane("lane-data",
                         {card("card-grids", "Grids",
                               {ui::DataGrid("Materials", columns,
                                             {{"metal", {{"Metal"}, {"0.9", act}}}, {"wood", {{"Wood"}, {"0.1", act}}}},
                                             {.node = {.id = "data-grid"}}),
                                ui::TreeTable("Prims", std::string("cube"), columns,
                                              {{"scene",
                                                {{"Scene"}, {"3 prims"}},
                                                act,
                                                act,
                                                true,
                                                false,
                                                {{"cube", {{"Cube"}, {"Mesh"}}, act}}}},
                                              {.node = {.id = "tree-table"}})}),
                          card("card-properties", "Properties",
                               {ui::PropertyGrid(
                                   {ui::InspectorRow("Name", "property-name", ui::Text("Cube").id("property-name")),
                                    ui::InspectorRow("Kind", "property-kind", ui::Text("Mesh").id("property-kind"))},
                                   {.node = {.id = "property-grid"}})}),
                          card("card-dock", "Docking",
                               {ui::DockSpace("Panels", dock,
                                              {{"scene", "Scene", act, {ui::Text("Scene panel")}},
                                               {"properties", "Properties", act, {ui::Text("Properties panel")}},
                                               {"log", "Log", act, {ui::Text("Log panel")}}},
                                              {.node = {.id = "dock-space", .style = {.height = Dimension::points(96)}},
                                               .resize_action = act})})}),
                    lane("lane-chrome",
                         {card("card-chrome", "Application chrome",
                               {ui::Toolbar("Tools",
                                            {ui::Button("Add", act).id("toolbar-add"),
                                             ui::Button("Play", act).id("toolbar-play")},
                                            {.id = "toolbar"}),
                                ui::Button("Disabled", act, {.node = {.id = "button-disabled"}, .disabled = true}),
                                ui::Breadcrumb("Location",
                                               {{"scene", "Scene", act}, {"cube", "Cube", act}, {"mesh", "Mesh"}},
                                               {.node = {.id = "breadcrumb"}})}),
                          card("card-progress", "Progress",
                               {ui::ProgressBar("Export", .72, {.node = {.id = "progress-bar"}}),
                                ui::ProgressBar("Indexing", std::nullopt,
                                                {.node = {.id = "progress-bar-indeterminate"}}),
                                ui::Spinner("Loading", 3, {.node = {.id = "spinner"}})})}),
                })
                .classes({"Lanes"}),
        };

        std::vector<ui::Element> root{
            std::move(menus.bar), ui::Text("Kumihimo UI Kit: the default look").classes({"Heading"}), std::move(view)};
        for (auto& element : cpp) root.push_back(std::move(element));
        root.push_back(ui::StatusBar("Status",
                                     {{"widgets", "Default look"}, {"theme", "Light", ui::StatusPlacement::trailing}},
                                     {.node = {.id = "status-bar"}}));
        // Inset past the status bar it would otherwise cover.
        root.push_back(ui::ToastStack({{"saved", "Project saved", ui::ToastSeverity::success, {}, {}, act}},
                                      {.node = {.id = "toast-stack"}, .inset = 40}));
        for (auto& menu : menus.menus) root.push_back(std::move(menu));
        root.push_back(std::move(searchable.list));
        for (auto& overlay : overlays(shown)) root.push_back(std::move(overlay));
        return ui::Column(std::move(root)).id("ui-kit").classes({"Kit"});
    }

    // The overlays `shown` opens, composed only while open: a document holds at most one Modal, so the Modal, the
    // Dialog and the CommandPalette each have a screen of their own.
    std::vector<ui::Element> overlays(const std::string& shown) {
        const std::string act = activate_.id();
        std::vector<ui::Element> layers;
        if (shown == "overlays") {
            layers.push_back(
                ui::Popup("spinner", {ui::Text("Popup: anchored content"), ui::Button("Apply", act).id("popup-apply")},
                          {.node = {.id = "popup"}, .open = true}));
            layers.push_back(ui::Tooltip("toolbar-play", "Tooltip: a short hint",
                                         {.node = {.id = "tooltip"}, .open = true, .side = ui::PopupSide::top}));
            layers.push_back(
                ui::Menu("Layer", "list-view",
                         {{"rename", "Rename", act}, {"duplicate", "Duplicate", act}, {"delete", "Delete", act, true}},
                         {.node = {.id = "menu"}, .open = true, .side = ui::PopupSide::right}));
            layers.push_back(
                ui::ContextMenu("Prim", "tree-table", context_.read(),
                                {{"focus", "Focus", act}, {"hide", "Hide", act}, {"isolate", "Isolate", act}},
                                {.node = {.id = "context-menu"}, .open = true}));
            layers.push_back(ui::DragPreview(drag_.read(), {ui::Text("Cube")},
                                             {.node = {.id = "drag-preview", .classes = {"Card"}}}));
            layers.push_back(
                ui::Portal({ui::Text("Portal: content in the overlay layer")},
                           {.id = "portal",
                            .classes = {"Card"},
                            .style = {.top = std::optional<float>{48.f}, .right = std::optional<float>{24.f}}}));
        } else if (shown == "modal") {
            layers.push_back(ui::Modal({ui::Column({ui::Text("Exporting frames").classes({"Heading"}),
                                                    ui::ProgressBar("Frames", .4, {.node = {.id = "modal-progress"}})})
                                            .id("modal-card")
                                            .classes({"Card"})
                                            .style({.width = Dimension::points(320),
                                                    .stack_horizontal = Align::center,
                                                    .stack_vertical = Align::center})},
                                       {.node = {.id = "modal"}, .open = true}));
        } else if (shown == "dialog") {
            layers.push_back(ui::Dialog("Save changes?",
                                        {ui::Text("Save the changes to theme.kumihimo before closing?"),
                                         ui::Row({ui::Spacer(), ui::Button("Discard", act).id("dialog-discard"),
                                                  ui::Button("Save", act).id("dialog-save").classes({"Primary"})})
                                             .classes({"Inline"})},
                                        {.node = {.id = "dialog"}, .open = true}));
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

    PlaceholderTextShaper text_;
    ui::LoadedView view_;
    StyleSheet sheet_;
    ui::Runtime app_;
    ui::ViewScope names_;
    ui::CommandHandle activate_, scroll_;
    Signal<TextEditState> notes_, search_;
    Signal<std::string> overlay_;
    Signal<bool> theme_open_, density_open_;
    Signal<Point> context_, drag_;
};

// A named snapshot scenario: what it does to the screen after launch, before the bundle records it.
struct Scenario {
    std::string_view name;
    std::string_view summary;
    void (*run)(Kit&);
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
void theme(ui::Runtime& app, Theme theme) {
    take(app.update([&](ui::Change& change) { change.theme(std::move(theme)); }));
}
constexpr Scenario scenarios[] = {
    {"baseline", "Launch state without a theme: every widget look falls back to the default values", [](Kit&) {}},
    {"dark", "The dark theme: the same widget looks and frame reading the dark token values",
     [](Kit& kit) { theme(kit.app(), dark_theme()); }},
    {"brand", "A brand theme over the default one: a teal accent and focus and rounder controls",
     [](Kit& kit) {
         auto brand = default_theme();
         set_token(brand, WidgetToken::accent, Color{.06f, .55f, .5f, 1});
         set_token(brand, WidgetToken::focus, Color{.06f, .55f, .5f, 1});
         set_token(brand, WidgetToken::control_radius, 12.f);
         theme(kit.app(), std::move(brand));
     }},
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
            if (std::string_view(name) == "dark") theme(app, dark_theme());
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

// Every schema kind is on the launch screen, and every C++-only widget on its screen, under its kebab-case ID.
int check_inventory() {
    const auto ids = screen_ids("");
    std::size_t kinds = 0;
    for (const auto& widget : ui::view_widgets()) {
        require(ids.contains(kebab(widget.kind)), "The UI Kit view shows no " + std::string(widget.kind) +
                                                      ": add a sample with the ID \"" + kebab(widget.kind) +
                                                      "\" to ui-kit.kumihimo");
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

int snapshot(std::string_view name, const std::string& directory) {
    const auto scenario = std::find_if(std::begin(scenarios), std::end(scenarios),
                                       [&](const Scenario& candidate) { return candidate.name == name; });
    if (scenario == std::end(scenarios)) {
        std::cerr << "Unknown UI Kit scenario '" << name << "'. Scenarios:\n";
        for (const auto& known : scenarios) std::cerr << "  " << known.name << ": " << known.summary << '\n';
        return 2;
    }
    Kit kit;
    auto& app = kit.app();
    const auto recording_errors = app.record();
    require(recording_errors.empty(), "The UI Kit could not start recording");
    scenario->run(kit);
    const auto recording = take(app.stop_recording());
#ifdef _WIN32
    // Readable fixed-cell coverage for the placeholder glyphs from installed Windows fonts; images depend on them.
    settings_native::Glyphs glyphs;
    const std::string glyph_identity = "win32-gdi-fixed-cell";
#else
    struct Marks final : GlyphRasterizer {
        std::uint64_t face_revision(FontId) const override { return 1; }
        Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override {
            return {GlyphBitmap{4, 6, 0, 6, std::vector<std::uint8_t>(24, 255)}, {}};
        }
    } glyphs;
    const std::string glyph_identity = "synthetic-fixture";
#endif
    GlyphCache cache(glyphs);
    CpuFrameCapture frames(&cache);
    const auto run = take(run_offscreen({&recording, &kit.text(), frames.backend(), &frames}));
    const auto bundle = take(build_snapshot_bundle(
        recording, run,
        {.producer = "kumihimo_ui_kit", .scenario = std::string(scenario->name), .glyphs = glyph_identity}));
    if (const auto written = write_snapshot_bundle(bundle, directory); !written.empty())
        (void)take(Result<int>{std::nullopt, written});
    std::cout << "UI Kit snapshot '" << scenario->name << "' written to " << directory << ":\n";
    for (const auto& file : bundle.files) std::cout << "  " << file.path << '\n';
    return 0;
}

// Fails unless the registered names are exactly the scenario table, so no scenario drops out of CTest.
int scenarios_registered(std::span<char* const> names) {
    std::set<std::string_view> registered;
    for (const std::string_view name : names) {
        require(registered.insert(name).second, "Snapshot scenario '" + std::string(name) + "' is registered twice");
        require(std::any_of(std::begin(scenarios), std::end(scenarios),
                            [&](const Scenario& scenario) { return scenario.name == name; }),
                "Unknown snapshot scenario '" + std::string(name) + "'");
    }
    for (const auto& scenario : scenarios)
        require(registered.contains(scenario.name),
                "Snapshot scenario '" + std::string(scenario.name) + "' is not registered");
    std::cout << "All " << std::size(scenarios) << " UI Kit snapshot scenarios are registered.\n";
    return 0;
}

int usage() {
    std::cerr << "Usage: kumihimo_ui_kit [--snapshot <scenario> <directory> | --snapshot-scenarios <scenario>...]\n"
                 "Without arguments, checks that the screen shows every widget kind kumihimo_view schema lists and\n"
                 "every C++-only widget, an overlay on the screen of the scenario that opens it, and that every\n"
                 "focusable control shows focus.\n"
                 "--snapshot writes the scenario's screen as a snapshot bundle in the directory.\n"
                 "--snapshot-scenarios fails unless the names are exactly the scenarios it knows.\n"
                 "Scenarios:\n";
    for (const auto& scenario : scenarios) std::cerr << "  " << scenario.name << ": " << scenario.summary << '\n';
    return 2;
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) return check_inventory();
        if (argc == 4 && std::string_view(argv[1]) == "--snapshot") return snapshot(argv[2], argv[3]);
        if (argc >= 3 && std::string_view(argv[1]) == "--snapshot-scenarios")
            return scenarios_registered({argv + 2, static_cast<std::size_t>(argc - 2)});
        return usage();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
