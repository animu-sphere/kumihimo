#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/ui/property_reflection.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include <kumihimo/ui/performance_panel.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/commands/execution.hpp>
#include <kumihimo/commands/palette.hpp>
#include <kumihimo/input/collection_drag.hpp>
#include <kumihimo/input/collection_selection.hpp>
#include <kumihimo/input/dock_drag.hpp>
#include <kumihimo/input/drag_drop.hpp>
#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/modal.hpp>
#include <kumihimo/input/number_drag.hpp>
#include <kumihimo/input/popup.hpp>
#include <kumihimo/input/scroll.hpp>
#include <kumihimo/input/split_pane.hpp>
#include <kumihimo/input/caret_blink.hpp>
#include <kumihimo/input/text_pointer.hpp>
#include <kumihimo/inspection/capabilities.hpp>
#include <kumihimo/inspection/semantic_diff.hpp>
#include <kumihimo/inspection/inspection.hpp>
#include <kumihimo/inspection/text_fonts.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/replay/replay_serialization.hpp>
#include <kumihimo/snapshot/snapshot_bundle.hpp>
#include <kumihimo/layout/layout_transitions.hpp>
#include <kumihimo/style/style_transitions.hpp>
#include <kumihimo/text/text_caret.hpp>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include "../../tools/benchmark/benchmark.hpp"
#include "cell_text.hpp"
#ifdef KUMIHIMO_EXAMPLE_LIBRARY
#include "screen.hpp"
#elif defined(_WIN32)
#include "../settings-starter/native_win32.hpp"
#include "file_dialog_win32.hpp"
#endif
#include "benchmark_fonts.hpp"
#include "reference_fonts.hpp"

using namespace kumihimo;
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
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
constexpr ui::SliderRange amount_range{0, 100, 5};
constexpr ui::NumberRange scale_range{0, 10, 0.1};
// Draft owners stay distinct from every item's name owner.
constexpr std::uint64_t scale_owner_base = 1000;
constexpr ui::NumberRange position_range{-1000, 1000, 0.1};
constexpr std::uint64_t position_owner_base = 2000; // + 3 * item + axis
constexpr std::uint64_t notes_owner_base = 3000;
constexpr std::uint64_t search_owner = 4000;
constexpr std::uint64_t palette_owner = 5000;
constexpr std::uint64_t material_owner = 6000;
constexpr std::uint64_t texture_owner_base = 7000;
constexpr float search_height = 32; // The Hierarchy search box above the tree.
constexpr float search_gap = 8;
constexpr ui::SplitPaneLimits pane_limits{140, 320, 8};
// Top/bottom splits of the docked panels keep each pane at least this tall.
constexpr ui::SplitPaneLimits stacked_limits{120, 120, 8};
// The docked workspace: the DockSpace's author ID and its panels, in their default order.
constexpr std::string_view dock_id = "dock";
const std::vector<std::pair<std::string, std::string>> panel_titles{
    {"hierarchy", "Hierarchy"}, {"inspector", "Inspector"}, {"performance", "Performance"}};
const std::vector<std::string> dock_placements{"center", "left", "right", "top", "bottom"};
DockPlacement dock_placement(std::string_view name) {
    const auto at = std::find(dock_placements.begin(), dock_placements.end(), name) - dock_placements.begin();
    require(at < static_cast<std::ptrdiff_t>(dock_placements.size()), "Unknown dock placement");
    return static_cast<DockPlacement>(at);
}
const std::string& dock_placement_name(DockPlacement placement) {
    return dock_placements[static_cast<std::size_t>(placement)];
}
// The default workspace: the Hierarchy left of the Inspector. The Performance panel opens on request.
DockLayout default_dock() {
    return {dock_split("main", DockAxis::horizontal, 220, dock_stack("left", {"hierarchy"}),
                       dock_stack("right", {"inspector"}))};
}
// The layout with `panel` shown: where it was, or as the last tab of the Inspector's group when the layout does not
// list it, as the default one does not list the Performance panel.
DockLayout show_panel(const DockLayout& layout, const std::string& panel) {
    if (dock_panel_stack(layout, panel)) return take(activate_panel(layout, panel));
    const auto stack = dock_panel_stack(layout, "inspector");
    return take(add_panel(layout, panel, stack ? *stack : dock_stacks(layout).front()->key));
}
// Whether the layout shows the panel in its stack.
bool panel_shown(const DockLayout& dock, std::string_view panel) {
    const auto stack = dock_panel_stack(dock, panel);
    if (!stack) return false;
    return find_dock_node(dock, *stack)->active == panel;
}
// The file that keeps the panel layout between runs of the window. A missing file is the first run; one that cannot be
// read, or that read_dock_layout rejects, leaves the default layout and is replaced once the panels are arranged
// differently.
class LayoutFile {
public:
    explicit LayoutFile(std::filesystem::path path) : path_(std::move(path)) {}

    // The stored layout, or none with what is wrong with the file, if anything is.
    Result<std::optional<DockLayout>> load() {
        std::error_code failed;
        if (!std::filesystem::exists(path_, failed) && !failed) return {std::optional<DockLayout>{}, {}};
        std::ifstream file(path_, std::ios::binary);
        // One byte past the limit is enough for read_dock_layout to reject the size.
        std::string json(max_dock_layout_bytes + 1, '\0');
        file.read(json.data(), static_cast<std::streamsize>(json.size()));
        json.resize(static_cast<std::size_t>(file.gcount()));
        if (file.bad() || (json.empty() && !file.eof()))
            return {std::nullopt, {{"layout_file", Severity::error, "", "The stored panel layout could not be read."}}};
        std::vector<std::string> known;
        for (const auto& [key, title] : panel_titles) known.push_back(key);
        auto layout = read_dock_layout(json, known);
        if (!layout) return {std::nullopt, std::move(layout.diagnostics)};
        return {std::move(layout.value), std::move(layout.diagnostics)};
    }
    // Writes the layout beside the file and then puts it in its place, so a failed write keeps the earlier one.
    std::vector<Diagnostic> save(const DockLayout& layout) const {
        auto json = write_dock_layout(layout);
        if (!json) return std::move(json.diagnostics);
        std::error_code failed;
        if (!path_.parent_path().empty()) std::filesystem::create_directories(path_.parent_path(), failed);
        auto staged = path_;
        staged += ".new";
        std::ofstream file(staged, std::ios::binary | std::ios::trunc);
        file << *json.value;
        file.close();
        if (file) std::filesystem::rename(staged, path_, failed);
        if (file && !failed) return {};
        std::error_code ignored;
        std::filesystem::remove(staged, ignored);
        return {{"layout_file", Severity::error, "", "The panel layout could not be stored."}};
    }

private:
    std::filesystem::path path_;
};
// The Performance panel observes the Inspector's own runtime through its frame profiler. It plots the newest frames
// and shows a new snapshot at most every performance_refresh seconds while the display is live, so its own updates
// are part of what it shows.
constexpr std::string_view performance_command = "performance";
constexpr std::size_t performance_frames = 120;
constexpr double performance_refresh = .1;
// The faces that supply the shown text, by name in the order of their first use, and the characters none of them has.
struct FontsShown {
    struct Face {
        std::string name;
        std::size_t glyphs = 0;
        std::size_t fallback = 0; // Of the glyphs, those of texts whose first face lacks the character.
        bool operator==(const Face&) const = default;
    };
    std::size_t texts = 0;
    std::vector<Face> faces;
    std::size_t missing = 0;
    std::string first_missing; // Its code point and where it is; the character itself cannot be shown.
    bool operator==(const FontsShown&) const = default;
};
using FaceNames = std::vector<std::pair<FontId, std::string>>;
FontsShown fonts_shown(const UiTree& tree, const std::vector<TextFontObservation>& observed, const FaceNames& names) {
    FontsShown shown{.texts = observed.size()};
    for (const auto& text : observed) {
        for (const auto& use : text.faces) {
            const auto named =
                std::find_if(names.begin(), names.end(), [&](const auto& entry) { return entry.first == use.face; });
            const auto name = named != names.end() ? named->second
                              : names.empty()      ? "Fixed cells"
                                                   : "Font " + std::to_string(use.face.value);
            auto face = std::find_if(shown.faces.begin(), shown.faces.end(),
                                     [&](const FontsShown::Face& entry) { return entry.name == name; });
            if (face == shown.faces.end()) face = shown.faces.insert(face, {name});
            face->glyphs += use.glyphs;
            if (use.fallback) face->fallback += use.glyphs;
        }
        if (!shown.missing && !text.missing.empty()) {
            const auto& value = std::get<std::string>(tree.get(text.node)->properties.find("text")->second);
            std::size_t at = text.missing.front();
            const auto scalar = inspector_text::decode(value, at);
            std::ostringstream code;
            code << "U+" << std::uppercase << std::hex << std::setw(4) << std::setfill('0') << scalar;
            // The nearest element at or above the Text that has an author ID.
            std::string place;
            const std::function<bool(NodeHandle)> locate = [&](NodeHandle node) {
                if (node == text.node) return true;
                for (const auto child : tree.children(node))
                    if (locate(child)) {
                        if (const auto& id = tree.get(child)->id; place.empty() && id) place = *id;
                        return true;
                    }
                return false;
            };
            (void)locate(tree.root());
            shown.first_missing = code.str() + (place.empty() ? "" : " in " + place);
        }
        shown.missing += text.missing.size();
    }
    return shown;
}
std::string fonts_status(const FontsShown& shown) {
    const auto count = [](std::size_t value, const char* noun) {
        return std::to_string(value) + " " + noun + (value == 1 ? "" : "s");
    };
    auto status = count(shown.texts, "text") + " shown with " + count(shown.faces.size(), "face") + ". ";
    if (!shown.missing) return status + "No missing characters.";
    return status + count(shown.missing, "missing character") + ", first " + shown.first_missing + ".";
}
struct PerformanceShown {
    ProfilingSnapshot snapshot;
    FontsShown fonts;
    bool capturing = false;
    bool paused = false;
    std::optional<std::uint64_t> selected;
};
// A clock that advances a fixed step at every reading, so window-free runs record repeatable durations.
class StepClock final : public ProfileClock {
public:
    explicit StepClock(std::uint64_t step) : step_(step) {}
    std::uint64_t now() noexcept override { return time_ += step_; }

private:
    std::uint64_t step_;
    std::uint64_t time_ = 0;
};
// Every split of a dock layout, in preorder.
void dock_splits(const DockNode& node, std::vector<const DockNode*>& splits) {
    if (!node.split()) return;
    splits.push_back(&node);
    for (const auto& pane : node.panes) dock_splits(pane, splits);
}
std::vector<const DockNode*> dock_splits(const DockLayout& layout) {
    std::vector<const DockNode*> splits;
    dock_splits(layout.root, splits);
    return splits;
}
std::string split_id(std::string_view key) { return std::string(dock_id) + "-split-" + std::string(key); }
constexpr float heading_min_width = 720; // Narrower windows show the header tools without the heading.
// USD's fallback display color, 50% gray, chosen through the Display tab's ColorPicker.
constexpr HsvColor default_color{0, 0, 0.5};
// The reflected item properties: the one table of editors, captions, ranges, choices, reset values and
// commands. The property card, its captions, the Modified badge, Reset and the action list derive from it.
const ui::PropertySchema item_schema = take(ui::PropertySchema::create(
    {{"general", "General"}, {"display", "Display"}},
    {{.id = "name", .caption = "Display name", .name = "Name", .section = "general", .command = "item.name"},
     {.id = "enabled",
      .caption = "Enabled",
      .section = "general",
      .editor = ui::PropertyEditor::checkbox,
      .command = "item.enabled",
      .reset = true},
     {.id = "amount",
      .caption = "Amount",
      .section = "general",
      .editor = ui::PropertyEditor::slider,
      .command = "item.amount",
      .slider = amount_range,
      .reset = 50},
     {.id = "scale",
      .caption = "Scale",
      .section = "general",
      .editor = ui::PropertyEditor::number,
      .command = "item.scale",
      .number = scale_range,
      .reset = 1.0},
     {.id = "position",
      .caption = "Position",
      .section = "general",
      .editor = ui::PropertyEditor::vector,
      .command = "item.position",
      .number = position_range,
      .components = {{"x", "X"}, {"y", "Y"}, {"z", "Z"}},
      .reset = std::vector<double>{0, 0, 0},
      // Contextual help spans the caption and control columns below Scale and Position.
      .hint = "Enter applies, Esc reverts, Up/Down or drag step."},
     // Multiple-line documentation; Enter starts a line and the field grows with its wrapped rows.
     {.id = "notes",
      .caption = "Notes",
      .section = "general",
      .editor = ui::PropertyEditor::multiline,
      .command = "item.notes"},
     {.id = "visibility",
      .caption = "Visibility",
      .section = "display",
      .editor = ui::PropertyEditor::choice,
      .command = "visibility",
      .choices = {{"inherited", "Inherited"}, {"visible", "Visible"}, {"hidden", "Hidden"}},
      .reset = std::string("inherited")},
     {.id = "shadows",
      .caption = "Shadows",
      .name = "Cast shadows",
      .section = "display",
      .editor = ui::PropertyEditor::toggle,
      .command = "item.shadows",
      .reset = true},
     // USD imageable purpose tokens.
     {.id = "purpose",
      .caption = "Purpose",
      .section = "display",
      .editor = ui::PropertyEditor::combo,
      .command = "purpose",
      .choices = {{"default", "Default"}, {"render", "Render"}, {"proxy", "Proxy"}, {"guide", "Guide"}},
      .reset = std::string("default")},
     {.id = "display-color",
      .caption = "Color",
      .name = "Display color",
      .section = "display",
      .editor = ui::PropertyEditor::color,
      .command = "color",
      .reset = default_color},
     // A material binding, searched by name among the scene's materials.
     {.id = "material",
      .caption = "Material",
      .section = "display",
      .editor = ui::PropertyEditor::searchable_combo,
      .command = "material",
      .choices = {{"none", "None"},
                  {"brick", "Brick"},
                  {"brushed_metal", "Brushed metal"},
                  {"ceramic", "Ceramic"},
                  {"chrome", "Chrome"},
                  {"concrete", "Concrete"},
                  {"copper", "Copper"},
                  {"fabric", "Fabric"},
                  {"glass", "Glass"},
                  {"gold", "Gold"},
                  {"leather", "Leather"},
                  {"marble", "Marble"},
                  {"painted_metal", "Painted metal"},
                  {"plastic", "Plastic"},
                  {"rubber", "Rubber"},
                  {"wood", "Wood"}},
      .reset = std::string("none")},
     // An image file path, typed or chosen through the host's file chooser. Kumihimo opens no chooser and
     // reads no file; the host checks the path and shows what it found below the field.
     {.id = "texture",
      .caption = "Texture",
      .section = "display",
      .editor = ui::PropertyEditor::file_path,
      .command = "item.texture",
      .file = {ui::FileDialogMode::open_file,
               "Choose texture",
               {{"Images", {"png", "jpg", "jpeg", "tga", "exr", "hdr"}}}},
      .reset = std::string()}}));
const ui::ReflectedProperty& reflected(std::string_view id) {
    const auto* property = item_schema.find(id);
    require(property != nullptr, "Inspector property is not reflected");
    return *property;
}
const std::vector<ui::PropertyChoice>& visibility_choices = reflected("visibility").choices;
const std::vector<ui::PropertyChoice>& purpose_choices = reflected("purpose").choices;
const std::vector<ui::PropertyChoice>& material_choices = reflected("material").choices;
const std::string& material_label(std::string_view key) {
    const auto found = std::find_if(material_choices.begin(), material_choices.end(),
                                    [&](const ui::PropertyChoice& choice) { return choice.key == key; });
    require(found != material_choices.end(), "Unknown Inspector material");
    return found->label;
}
const std::span<const ui::PropertySection> sections = item_schema.sections();
// The files a window-free run finds at texture paths; the Windows host checks its disk instead.
const std::set<std::string, std::less<>> fixture_files{"textures/brick.png", "textures/marble.jpg",
                                                       "textures/wood.png"};
template<class T> const T& reset_value(std::string_view id) { return std::get<T>(*reflected(id).reset); }
// Collapsible help topics below the property card, each with its own `help.<key>` toggle. Each line is a
// RichText paragraph: keys are bold, and a link runs an ordinary command.
struct HelpTopic {
    std::string key;
    std::string label;
    std::vector<std::vector<ui::RichContent>> lines;
};
const std::vector<HelpTopic> help_topics{
    {"items",
     "Items",
     {{ui::RichSpan{"Edits are kept per item."}},
      {ui::RichSpan{"Drag rows or "}, ui::Strong("Alt+Up/Down"), ui::RichSpan{" to reorder."}},
      {ui::RichSpan{"Edit every item in the "}, ui::RichLink{"items", "Items table", "section.items"},
       ui::RichSpan{"."}}}},
    {"editing",
     "Text editing",
     {{ui::Strong("Ctrl+A/C/X/V"), ui::RichSpan{": select/copy/cut/paste."}},
      {ui::Strong("Arrows"), ui::RichSpan{", "}, ui::Strong("Home/End"), ui::RichSpan{", "},
       ui::Strong("Backspace/Delete"), ui::RichSpan{"."}}}}};
// The payload type of a Display color dragged from its swatch onto Hierarchy rows.
constexpr std::string_view color_payload = "application/x-hsv-color";
struct Item {
    std::string id;
    TextEditState name;
    bool enabled = true;
    int amount = 50;
    double scale = 1;                            // Accepted number.
    TextEditState scale_draft;                   // Pending NumberInput text; Enter applies, Escape reverts.
    std::array<double, 3> position{};            // Accepted X/Y/Z.
    std::array<TextEditState, 3> position_draft; // Pending VectorInput component drafts.
    std::string visibility = "inherited";
    bool shadows = true;
    std::string purpose = "default";
    HsvColor color = default_color; // Accepted HSV, keeping its hue while gray.
    std::string material = "none";
    TextEditState notes;   // Multiple-line documentation; like the name, Reset keeps it.
    TextEditState texture; // An image file path; Reset empties it.
    bool operator==(const Item&) const = default;
};
// Host-edited strings: the shown item's single-line display name, multiple-line notes and texture path, and
// the Hierarchy search, command palette and Material queries, which are view state shared by every item. Each
// has its own editor ID, command and feedback subject; all share copy/paste and IME routing.
enum class TextField : std::uint8_t { name, notes, search, palette, material, texture };
constexpr std::array all_text_fields{TextField::name,    TextField::notes,    TextField::search,
                                     TextField::palette, TextField::material, TextField::texture};
struct TextFieldInfo {
    const char* id;
    const char* command;
    const char* subject; // Feedback label.
};
constexpr std::array<TextFieldInfo, 6> text_fields{{{"name", "item.name", "Name"},
                                                    {"notes", "item.notes", "Notes"},
                                                    {"search", "hierarchy.search", "Search"},
                                                    {"palette-search", "palette.search", "Command search"},
                                                    {"material", "material.search", "Material search"},
                                                    {"texture-path", "item.texture", "Texture"}}};
const TextFieldInfo& info(TextField field) { return text_fields[static_cast<std::size_t>(field)]; }
std::optional<TextField> text_command(std::string_view command) {
    for (const auto field : all_text_fields)
        if (command == info(field).command) return field;
    return std::nullopt;
}
// Host-edited numeric drafts: Scale's NumberInput, then the Position VectorInput components. Each
// field has its own accepted value, draft, command and range; reset values come from the schema.
struct NumberField {
    const char* id;
    const char* command;
    const char* name; // Feedback label.
    ui::NumberRange range;
};
constexpr std::array<NumberField, 4> number_fields{{{"scale", "item.scale", "Scale", scale_range},
                                                    {"position-x", "item.position.x", "Position", position_range},
                                                    {"position-y", "item.position.y", "Position", position_range},
                                                    {"position-z", "item.position.z", "Position", position_range}}};
double number_reset(std::size_t field) {
    return field == 0 ? reset_value<double>("scale") : reset_value<std::vector<double>>("position")[field - 1];
}
template<class I> auto& number_value(I& item, std::size_t field) {
    return field == 0 ? item.scale : item.position[field - 1];
}
template<class I> auto& number_draft(I& item, std::size_t field) {
    return field == 0 ? item.scale_draft : item.position_draft[field - 1];
}
std::optional<std::size_t> number_command(std::string_view command) {
    for (std::size_t i = 0; i < number_fields.size(); ++i)
        if (command == number_fields[i].command) return i;
    return std::nullopt;
}
// A draft that differs from its accepted value's canonical text.
bool pending(const Item& item, std::size_t field) {
    return number_draft(item, field).text != ui::format_number(number_value(item, field));
}
// One generation's observation of an item's reflected properties.
ui::PropertyObservations observe(const Item& item) {
    std::vector<ui::NumberObservation> position;
    for (std::size_t axis = 0; axis < 3; ++axis) position.push_back({item.position[axis], item.position_draft[axis]});
    return {{"name", item.name},
            {"enabled", item.enabled},
            {"amount", item.amount},
            {"scale", ui::NumberObservation{item.scale, item.scale_draft}},
            {"position", std::move(position)},
            {"notes", item.notes},
            {"visibility", item.visibility},
            {"shadows", item.shadows},
            {"purpose", item.purpose},
            {"display-color", item.color},
            {"material", item.material},
            {"texture", item.texture}};
}
// True when Reset would change a property; the display name and notes have no reset value.
bool modified(const Item& item) { return ui::modified(item_schema, observe(item)); }
// Application edit history. The host owns it: an entry records the accepted item data before and
// after one edit, never view state such as selection, tabs, popups, panes or pending numeric drafts.
struct TextData {
    std::string text;
    std::size_t anchor = 0, caret = 0; // Restored with the text; not part of content agreement.
};
struct ItemData {
    std::string id;
    TextData name, notes, texture;
    bool enabled = true;
    int amount = 50;
    double scale = 1;
    std::array<double, 3> position{};
    std::string visibility, purpose;
    bool shadows = true;
    HsvColor color;
    std::string material;
};
using Document = std::vector<ItemData>; // In Hierarchy order.
Document document(const std::vector<Item>& items) {
    Document result;
    for (const auto& item : items)
        result.push_back({item.id,
                          {item.name.text, item.name.anchor, item.name.caret},
                          {item.notes.text, item.notes.anchor, item.notes.caret},
                          {item.texture.text, item.texture.anchor, item.texture.caret},
                          item.enabled,
                          item.amount,
                          item.scale,
                          item.position,
                          item.visibility,
                          item.purpose,
                          item.shadows,
                          item.color,
                          item.material});
    return result;
}
bool same_content(const ItemData& a, const ItemData& b) {
    return a.id == b.id && a.name.text == b.name.text && a.notes.text == b.notes.text &&
           a.texture.text == b.texture.text && a.enabled == b.enabled && a.amount == b.amount && a.scale == b.scale &&
           a.position == b.position && a.visibility == b.visibility && a.purpose == b.purpose &&
           a.shadows == b.shadows && a.color == b.color && a.material == b.material;
}
bool same_content(const Document& a, const Document& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const ItemData& x, const ItemData& y) { return same_content(x, y); });
}
// Empties a query with a new revision, so requests against the replaced query reject.
void clear_text(TextEditState& state) {
    state.text.clear();
    state.anchor = state.caret = 0;
    state.composition.reset();
    ++state.revision;
}
// Replaces a restored text with a new revision, so requests against the replaced text reject.
void restore_text(TextEditState& state, const TextData& data) {
    if (state.text == data.text) return;
    state.text = data.text;
    state.anchor = std::min(data.anchor, data.text.size());
    state.caret = std::min(data.caret, data.text.size());
    state.composition.reset();
    ++state.revision;
}
constexpr std::size_t history_limit = 100;
struct HistoryEntry {
    std::string command;           // The first command of a merged entry, such as `item.name`.
    std::string selected, section; // Where the edit was made; Undo and Redo return there.
    Document before, after;
    CollectionSelection selection; // The Hierarchy selection the edit applied to.
};
struct History {
    std::vector<std::shared_ptr<const HistoryEntry>> entries;
    std::size_t cursor = 0; // Entries before the cursor are done; the rest form the redo branch.
    // Merge key of the top entry while later edits may still join it.
    std::optional<std::string> open;
    bool can_undo() const { return cursor > 0; }
    bool can_redo() const { return cursor < entries.size(); }
};
// At most one popup is open: an item menu, a menu bar menu, the Purpose or Material list or the Display
// color panel.
enum class OpenMenu { none, actions, context, purpose, color, material, bar };
// The window's menu bar. Each menu lists commands the palette also offers; its key forms the trigger's
// menubar.<key> command, which opens the menu or closes it while it is open. An entry naming a submenu.<key>
// command is a submenu item: that command opens its submenu of further commands, or closes it while open.
struct BarMenu {
    const char* key;
    const char* label;
    std::vector<const char*> commands;
};
struct BarSubmenu {
    const char* command; // submenu.<key>
    const char* label;
    std::vector<const char*> commands;
};
const std::vector<BarMenu> bar_menus{
    {"edit", "Edit", {"edit.undo", "edit.redo", "hierarchy.select_all", "hierarchy.clear_search"}},
    {"item", "Item", {"item.rename", "item.enabled", "item.shadows", "item.reset", "check.start"}},
    {"view", "View", {"section.general", "section.display", "submenu.panels", "dock.reset"}},
    {"help", "Help", {"help.items", "help.editing"}},
};
const std::vector<BarSubmenu> bar_submenus{
    {"submenu.panels", "Panels", {"dock.show.hierarchy", "dock.show.inspector", "dock.show.performance"}},
};
const BarSubmenu* bar_submenu(std::string_view command) {
    const auto found = std::find_if(bar_submenus.begin(), bar_submenus.end(),
                                    [&](const BarSubmenu& submenu) { return submenu.command == command; });
    return found == bar_submenus.end() ? nullptr : &*found;
}
// The key of the bar menu that lists a command.
std::string bar_menu_of(std::string_view command) {
    for (const auto& menu : bar_menus)
        for (const auto* entry : menu.commands)
            if (entry == command) return menu.key;
    return {};
}
constexpr float menu_bar_height = 28;
// The status bar along the bottom of the window reports the selection, a running check, the edit history and
// the item count.
constexpr float status_bar_height = 24;
// The window opens at this size, so the workspace between the menu bar and the status bar is 960x360.
constexpr Size default_viewport{960, 360 + menu_bar_height + status_bar_height};
// Check items: host-run work that looks for item settings that are probably mistakes. It first
// collects the items to check, showing a Spinner while the amount is unknown, then checks one item per
// step, showing how much is done with a ProgressBar. Real work would run on a worker and report progress;
// this example paces it by the host clock that App::advance receives, so window-free checks drive it exactly.
constexpr double check_collect_seconds = .8; // One Spinner turn.
constexpr double check_step_seconds = .08;
constexpr std::size_t check_shown_issues = 3; // Result rows; the summary counts the rest.
struct CheckIssue {
    std::string item;    // Its result row selects this item.
    std::string message; // For example "Cube casts shadows while hidden".
};
struct ItemCheck {
    std::vector<std::string> order; // The item IDs to check, in Hierarchy order when the check started.
    std::optional<double> started;  // Host time of the first advance after Check items.
    bool collecting = true;         // Until check_collect_seconds have passed: the amount is unknown.
    std::uint32_t spin = 0;         // The Spinner's step while collecting.
    std::size_t checked = 0;        // Items checked so far, in `order`.
    bool cancelled = false;
    std::vector<CheckIssue> issues;
    bool running() const { return !cancelled && checked < order.size(); }
    // The completed fraction, or nothing while collecting.
    std::optional<double> progress() const {
        if (collecting) return std::nullopt;
        return static_cast<double>(checked) / static_cast<double>(order.size());
    }
};
// A toast in the window's bottom-right corner. The `result` notice reports an edit and offers Undo while that
// edit is still the last one done; the `feedback` notice reports why the last edit could not finish.
struct Notice {
    std::string key;
    ui::ToastSeverity severity = ui::ToastSeverity::info;
    std::string message;
    std::shared_ptr<const HistoryEntry> entry; // The reported edit; while set, the notice offers Undo.
    std::optional<double> shown;               // Host time of the first advance that showed it.
    bool operator==(const Notice&) const = default;
};
constexpr std::array<const char*, 2> notice_keys{"result", "feedback"};
// What one item's check finds, named by its display name at the time it is checked.
std::vector<std::string> check_item(const Item& item) {
    std::vector<std::string> found;
    if (item.visibility == "hidden" && item.shadows) found.push_back(item.name.text + " casts shadows while hidden");
    if (item.scale == 0) found.push_back(item.name.text + " has zero scale");
    return found;
}
// What a check found, or how far it got before it was cancelled.
std::string check_summary(const ItemCheck& check) {
    const auto total = std::to_string(check.order.size());
    const auto count = check.issues.size();
    if (check.cancelled) return "Cancelled after " + std::to_string(check.checked) + " of " + total + " items";
    if (count == 0) return "Checked " + total + " items: no issues";
    return "Checked " + total + " items: " + std::to_string(count) + (count == 1 ? " issue" : " issues");
}
struct State {
    std::vector<Item> items;
    std::string selected = "cube";                   // The item the Inspector shows; always one of the selected keys.
    CollectionSelection selection{{"cube"}, "cube"}; // The Hierarchy's multiple selection.
    bool expanded = true;
    std::string section = "general"; // Shown Inspector tab; shared by every item.
    bool editing_table_name = false;
    std::set<std::string, std::less<>> help_open{"items"}; // Expanded help topics; shared by every item.
    // The docked panels' arrangement: view state, so moving and resizing panels record no history.
    DockLayout dock = default_dock();
    OpenMenu menu = OpenMenu::none;
    std::string bar_menu;    // The open menu bar menu's key while `menu` is OpenMenu::bar.
    std::string bar_submenu; // The submenu.<key> command of its open submenu, or empty.
    Point position;
    // The Hierarchy search query; view state, so it is never recorded in history. While its committed
    // text is not empty, the Hierarchy shows only matching rows and their ancestors.
    TextEditState search;
    // The command palette: view state, so opening, typing and moving its active row record no history.
    // While it is open it is the only interactive layer; running a command from it closes it.
    bool palette = false;
    TextEditState palette_query;
    std::optional<std::string> palette_active; // The highlighted command; absent means the first enabled match.
    // The Material field's query: view state, so typing and moving its active option record no history. While
    // its list is closed it shows the shown item's material, selected so typing replaces it; typing opens the
    // list, which shows the matching materials. Choosing one stores it on the shown item.
    TextEditState material_query;
    std::optional<std::string> material_active; // The highlighted material; absent means the first enabled match.
    // What the host found at the shown item's texture path, shown below the field; empty when it is fine.
    // View state the host recomputes before every presentation, so it is never recorded in history.
    std::string texture_status;
    // The running or finished item check whose progress or results show below the Hierarchy; view state,
    // so it is never recorded in history.
    std::optional<ItemCheck> check;
    // Toasts in the order they appeared, newest last; view state, so they are never recorded in history.
    std::vector<Notice> notices;
    History history;
    const Notice* notice(std::string_view key) const {
        const auto found =
            std::find_if(notices.begin(), notices.end(), [&](const Notice& notice) { return notice.key == key; });
        return found == notices.end() ? nullptr : &*found;
    }
    // Shows `notice` in place of one with the same key, or removes that key's notice when `notice` is empty.
    void notify(std::string_view key, std::optional<Notice> notice) {
        std::erase_if(notices, [&](const Notice& shown) { return shown.key == key; });
        if (notice) notices.push_back(std::move(*notice));
    }
    const Item& item() const {
        const auto found =
            std::find_if(items.begin(), items.end(), [&](const Item& item) { return item.id == selected; });
        require(found != items.end(), "Selected Inspector item is missing");
        return *found;
    }
    Item& item() {
        const auto found =
            std::find_if(items.begin(), items.end(), [&](const Item& item) { return item.id == selected; });
        require(found != items.end(), "Selected Inspector item is missing");
        return *found;
    }
    // Every selected item, in Hierarchy order; bulk commands apply to all of them.
    std::vector<Item*> chosen() {
        std::vector<Item*> result;
        for (auto& item : items)
            if (std::find(selection.keys.begin(), selection.keys.end(), item.id) != selection.keys.end())
                result.push_back(&item);
        return result;
    }
};
template<class S> auto& text_field(S& state, TextField field) {
    return field == TextField::search     ? state.search
           : field == TextField::palette  ? state.palette_query
           : field == TextField::material ? state.material_query
           : field == TextField::name     ? state.item().name
           : field == TextField::texture  ? state.item().texture
                                          : state.item().notes;
}
// Whether the committed query filters the Hierarchy; an open preedit does not filter until committed.
// Only an empty (or all-whitespace) query matches the empty text.
bool searching(const State& state) { return !ui::search_matches(state.search.text, ""); }
// Original line icons, drawn on a 24-unit grid in the text color: the Hierarchy's item kinds and the toolbar tools.
std::string icon_svg(std::string_view body) {
    return std::string(
               R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" )"
               R"(stroke-width="2" stroke-linecap="round" stroke-linejoin="round">)") +
           std::string(body) + "</svg>";
}
std::string_view item_icon_body(std::string_view id) {
    if (id == "scene") return R"(<path d="M12 3 3 8l9 5 9-5z"/><path d="M3 13l9 5 9-5"/>)";
    if (id == "cube") return R"(<path d="M12 3 4 7.5v9L12 21l8-4.5v-9z"/><path d="M4 7.5 12 12l8-4.5M12 12v9"/>)";
    if (id == "sphere") return R"(<circle cx="12" cy="12" r="8.5"/><ellipse cx="12" cy="12" rx="8.5" ry="3.5"/>)";
    if (id == "light")
        return R"(<path d="M9 18h6M10 21h4"/><path d="M12 3a6 6 0 0 0-3.5 10.9c.6.5 1 1.2 1 2.1h5c0-.9.4-1.6 1-2.1A6 6 0 0 0 12 3z"/>)";
    if (id == "camera")
        return R"(<rect x="3" y="7" width="14" height="10" rx="2"/><path d="M17 10.5l4-2.5v8l-4-2.5"/>)";
    return R"(<rect x="5" y="5" width="14" height="14" rx="3"/>)";
}
std::string item_icon(std::string_view id) { return icon_svg(item_icon_body(id)); }
const std::string& tool_icon(std::string_view tool) {
    static const std::string rename = icon_svg(R"(<path d="M4 20h4L19 9l-4-4L4 16z"/><path d="M13.5 6.5l4 4"/>)");
    static const std::string reset = icon_svg(R"(<path d="M4 12a8 8 0 1 0 2.3-5.7"/><path d="M4 4v4h4"/>)");
    static const std::string undo = icon_svg(R"(<path d="M9 14 4 9l5-5"/><path d="M4 9h10a6 6 0 0 1 0 12h-3"/>)");
    static const std::string redo = icon_svg(R"(<path d="M15 14l5-5-5-5"/><path d="M20 9H10a6 6 0 0 0 0 12h3"/>)");
    return tool == "rename" ? rename : tool == "reset" ? reset : tool == "undo" ? undo : redo;
}
// Scene and its children as TreeView items, filtered by the search query: matching rows and their
// ancestors. Starting a search expands Scene; Scene's disclosure still follows the host's flag, so
// it can be collapsed while a search keeps matching children under it.
std::vector<ui::TreeItem> hierarchy_items(const State& state) {
    std::vector<ui::TreeItem> children;
    for (std::size_t i = 1; i < state.items.size(); ++i) {
        const auto& item = state.items[i];
        children.push_back(
            {.key = item.id, .label = item.name.text, .action = "select." + item.id, .icon = item_icon(item.id)});
    }
    auto rows = ui::filter_items({{.key = "scene",
                                   .label = state.items.front().name.text,
                                   .action = "select.scene",
                                   .toggle_action = "scene.toggle",
                                   .expanded = state.expanded,
                                   .children = std::move(children),
                                   .icon = item_icon("scene")}},
                                 state.search.text);
    if (!rows.empty() && !rows.front().children.empty()) rows.front().expanded = state.expanded;
    return rows;
}
// The selected keys the filtered Hierarchy shows; hidden selected items stay selected.
std::vector<std::string> shown_selection(const State& state, const std::vector<ui::TreeItem>& items) {
    std::set<std::string, std::less<>> shown;
    std::function<void(const std::vector<ui::TreeItem>&)> walk = [&](const auto& level) {
        for (const auto& item : level) {
            shown.insert(item.key);
            walk(item.children);
        }
    };
    walk(items);
    std::vector<std::string> keys;
    for (const auto& key : state.selection.keys)
        if (shown.contains(key)) keys.push_back(key);
    return keys;
}
// The status bar's items: the selection and a running or finished check at the leading end, the edit history
// and the item count, or how many items the search matches, at the trailing end. Each says what it counts.
std::vector<ui::StatusItem> status_items(const State& state) {
    const auto plural = [](std::size_t count, const char* one, const char* many) {
        return std::to_string(count) + (count == 1 ? one : many);
    };
    std::vector<ui::StatusItem> items;
    const auto selected = state.selection.keys.size();
    items.push_back({"selection", selected > 1 ? std::to_string(selected) + " items selected"
                                               : state.item().name.text + " selected"});
    if (const auto& check = state.check) {
        // The check stays visible here while its panel is hidden behind another docked tab.
        const auto total = std::to_string(check->order.size());
        items.push_back({"check", !check->running() ? check_summary(*check)
                                  : check->collecting
                                      ? "Collecting items"
                                      : "Checking items: " + std::to_string(check->checked) + " of " + total});
    }
    const auto done = state.history.cursor;
    const auto undone = state.history.entries.size() - done;
    auto history = done == 0 ? std::string("No edits") : plural(done, " edit", " edits");
    if (undone > 0) history += ", " + std::to_string(undone) + " undone";
    items.push_back({"history", std::move(history), ui::StatusPlacement::trailing});
    const auto total = state.items.size();
    if (searching(state)) {
        const auto matches = std::count_if(state.items.begin(), state.items.end(), [&](const Item& item) {
            return ui::search_matches(state.search.text, item.name.text);
        });
        items.push_back({"items", std::to_string(matches) + " of " + plural(total, " item", " items") + " match",
                         ui::StatusPlacement::trailing});
    } else
        items.push_back({"items", plural(total, " item", " items"), ui::StatusPlacement::trailing});
    return items;
}
constexpr std::size_t default_extra_items = 12;
State initial_state(std::size_t extra_items = default_extra_items) {
    State state;
    for (const auto& [id, label] : std::vector<std::pair<std::string, std::string>>{
             {"scene", "Scene"}, {"cube", "Cube"}, {"sphere", "Sphere"}, {"light", "Light"}, {"camera", "Camera"}})
        state.items.push_back({id, take(make_text_edit_state(state.items.size() + 1, label))});
    for (std::size_t i = 0; i < extra_items; ++i)
        state.items.push_back({"extra" + std::to_string(i),
                               take(make_text_edit_state(state.items.size() + 1, "Extra " + std::to_string(i)))});
    for (std::size_t i = 0; i < state.items.size(); ++i) {
        state.items[i].scale_draft = take(make_text_edit_state(scale_owner_base + i, ui::format_number(1)));
        for (std::size_t axis = 0; axis < 3; ++axis)
            state.items[i].position_draft[axis] =
                take(make_text_edit_state(position_owner_base + 3 * i + axis, ui::format_number(0)));
        const auto notes = state.items[i].id == "cube"    ? "Unit cube for layout checks.\nKeep it at the origin."
                           : state.items[i].id == "scene" ? "Root of the example stage."
                                                          : "";
        state.items[i].notes = take(make_text_edit_state(notes_owner_base + i, notes, TextLines::multiple));
        state.items[i].texture = take(make_text_edit_state(texture_owner_base + i, ""));
    }
    state.search = take(make_text_edit_state(search_owner, ""));
    state.palette_query = take(make_text_edit_state(palette_owner, ""));
    state.material_query = take(make_text_edit_state(material_owner, ""));
    return state;
}
// The materials the Material list shows for its query: every one until the person types.
std::vector<ui::ComboBoxOption> material_options(const State& state) {
    std::vector<ui::ComboBoxOption> options;
    for (const auto& [key, label] : material_choices) options.push_back({key, label, "material." + key});
    return ui::search_options(std::move(options), state.material_query.text, state.item().material);
}
// Keeps the Material field consistent with the shown item before every presentation. While the list is
// closed the query shows the item's material, all selected, with a new revision whenever it changes, so
// requests against a replaced query reject. While it is open the active option stays among the matches.
void present_material(State& state) {
    if (state.menu != OpenMenu::material) {
        state.material_active.reset();
        auto& query = state.material_query;
        const auto& label = material_label(state.item().material);
        if (query.text == label || query.composition) return;
        query.text = label;
        query.anchor = 0;
        query.caret = label.size();
        ++query.revision;
        return;
    }
    state.material_active = ui::active_option(material_options(state), state.material_active);
}
// Scene is items[0] and every other item is its child, in Hierarchy order. Returns the source's
// index among the children after a move to `target`, or nothing when the drop is not a move.
std::optional<std::size_t> move_index(const State& state, std::string_view source, const CollectionDropTarget& target) {
    std::vector<std::string_view> children;
    for (std::size_t i = 1; i < state.items.size(); ++i) children.push_back(state.items[i].id);
    const auto from = std::find(children.begin(), children.end(), source);
    if (from == children.end()) return {};
    std::size_t insert = 0;
    if (target.key == state.items.front().id) {
        // After the expanded Scene row is the first child position; nothing goes before the root.
        if (target.placement != DropPlacement::after) return {};
    } else {
        const auto at = std::find(children.begin(), children.end(), target.key);
        if (at == children.end()) return {};
        insert = static_cast<std::size_t>(at - children.begin()) + (target.placement == DropPlacement::after ? 1 : 0);
    }
    const auto index = static_cast<std::size_t>(from - children.begin());
    if (insert > index) --insert;
    if (insert == index) return {};
    return insert;
}
bool move_item(State& state, std::string_view source, const CollectionDropTarget& target) {
    const auto index = move_index(state, source, target);
    if (!index) return false;
    const auto from =
        std::find_if(state.items.begin() + 1, state.items.end(), [&](const Item& item) { return item.id == source; });
    auto moved = std::move(*from);
    state.items.erase(from);
    state.items.insert(state.items.begin() + 1 + static_cast<std::ptrdiff_t>(*index), std::move(moved));
    return true;
}
// The Hierarchy item a Display color drop over `target` would recolor with `from`'s color: another
// item whose color differs. Drops that would change nothing show no ring and request nothing.
std::optional<std::string> color_drop(const State& state, std::string_view from,
                                      const std::optional<DragOver>& target) {
    constexpr std::string_view prefix = "hierarchy-item-";
    if (!target || target->operation != DragOperation::copy || !target->target.starts_with(prefix)) return {};
    const auto key = std::string_view(target->target).substr(prefix.size());
    const auto find = [&](std::string_view id) {
        return std::find_if(state.items.begin(), state.items.end(), [&](const Item& item) { return item.id == id; });
    };
    const auto source = find(from), recolored = find(key);
    if (source == state.items.end() || recolored == state.items.end() || source == recolored ||
        source->color == recolored->color)
        return {};
    return std::string(key);
}
// Applies one side of a history entry: the Hierarchy order and every changed value. Unchanged fields
// keep their editor state, including a pending numeric draft; a changed number replaces its draft.
void restore(State& state, const Document& target) {
    std::vector<Item> items;
    for (const auto& data : target) {
        const auto found =
            std::find_if(state.items.begin(), state.items.end(), [&](const Item& item) { return item.id == data.id; });
        require(found != state.items.end(), "History names a missing Inspector item");
        auto item = std::move(*found);
        restore_text(item.name, data.name);
        restore_text(item.notes, data.notes);
        restore_text(item.texture, data.texture);
        item.enabled = data.enabled;
        item.amount = data.amount;
        for (std::size_t i = 0; i < number_fields.size(); ++i) {
            const auto value = i == 0 ? data.scale : data.position[i - 1];
            if (number_value(item, i) == value) continue;
            number_value(item, i) = value;
            auto& draft = number_draft(item, i);
            draft.text = ui::format_number(value);
            draft.anchor = draft.caret = draft.text.size();
            ++draft.revision;
        }
        item.visibility = data.visibility;
        item.shadows = data.shadows;
        item.purpose = data.purpose;
        item.color = data.color;
        item.material = data.material;
        items.push_back(std::move(item));
    }
    require(items.size() == state.items.size(), "History must name every Inspector item");
    state.items = std::move(items);
}
// Records the accepted change from `before` to `after` under a merge key. An edit with the top
// entry's open key joins it; a joined entry that returns to its start is removed. A new entry
// discards the redo branch.
void record(const State& before, State& after, std::string_view command, std::string key) {
    auto from = document(before.items), to = document(after.items);
    if (same_content(from, to)) return;
    auto& history = after.history;
    if (history.open == key && history.can_undo() && !history.can_redo()) {
        auto merged = *history.entries.back();
        merged.after = std::move(to);
        if (same_content(merged.before, merged.after)) {
            history.entries.pop_back();
            --history.cursor;
            history.open.reset();
        } else {
            history.entries.back() = std::make_shared<const HistoryEntry>(std::move(merged));
        }
        return;
    }
    history.entries.resize(history.cursor);
    history.entries.push_back(std::make_shared<const HistoryEntry>(HistoryEntry{
        std::string(command), before.selected, before.section, std::move(from), std::move(to), before.selection}));
    if (history.entries.size() > history_limit) history.entries.erase(history.entries.begin());
    history.cursor = history.entries.size();
    history.open = std::move(key);
}
CommandObjectIds item_ids(const State& state) {
    CommandObjectIds ids;
    for (const auto& item : state.items) ids.insert(item.id);
    return ids;
}
ValidationContext action_context(const State& state) {
    ValidationContext context{{"scene.toggle", "item.rename", "item.reset", "menu.open", "menu.close", "menu.context",
                               "dock.resize", "edit.undo", "edit.redo", "selection.show", "hierarchy.select_all"}};
    // Each panel's tab shows it in its stack, and the button beside the tabs closes it.
    for (const auto& [key, title] : panel_titles) {
        context.actions.insert("dock.show." + key);
        context.actions.insert("dock.close." + key);
    }
    // Every editor the reflected properties generate requests one of the schema's actions.
    for (const auto& action : item_schema.actions()) context.actions.insert(action);
    context.actions.insert("hierarchy.search");
    // Palette rows request their command directly, so Clear search is also an action.
    context.actions.insert("hierarchy.clear_search");
    context.actions.insert("dock.reset");
    for (auto& action : ui::performance_panel_actions(performance_command)) context.actions.insert(std::move(action));
    context.actions.insert("palette.search");
    context.actions.insert("palette.close");
    context.actions.insert("palette.active");
    for (const auto& menu : bar_menus) context.actions.insert(std::string("menubar.") + menu.key);
    for (const auto& submenu : bar_submenus) context.actions.insert(submenu.command);
    for (const auto* action : {"check.start", "check.cancel", "check.close"}) context.actions.insert(action);
    for (const auto& item : state.items) {
        context.actions.insert("select." + item.id);
        context.actions.insert("table.edit." + item.id);
        context.actions.insert("table.enabled." + item.id);
    }
    context.actions.insert("section.items");
    context.actions.insert("table.done");
    for (const auto& [key, label] : sections) context.actions.insert("section." + key);
    for (const auto& topic : help_topics) context.actions.insert("help." + topic.key);
    for (const auto* key : notice_keys) context.actions.insert(std::string("notice.dismiss.") + key);
    return context;
}
// Presentation of the commands people and agents find by name, in the palette and the capability
// manifest. Other commands keep their ID as their label.
struct CommandText {
    const char* label;
    const char* category;
    const char* description;
};
const std::map<std::string, CommandText, std::less<>> command_texts{
    {"edit.undo", {"Undo", "Edit", "Undo the last edit."}},
    {"edit.redo", {"Redo", "Edit", "Redo the last undone edit."}},
    {"item.rename", {"Rename", "Item", "Show General and edit the shown item's display name."}},
    {"item.enabled", {"Toggle enabled", "Item", "Turn every selected item on or off."}},
    {"item.shadows", {"Toggle cast shadows", "Item", "Turn cast shadows on or off for the shown item."}},
    {"item.reset", {"Reset properties", "Item", "Restore every selected item's properties except its name."}},
    {"hierarchy.select_all", {"Select all", "Hierarchy", "Add every visible row to the selection."}},
    {"hierarchy.clear_search", {"Clear search", "Hierarchy", "Empty the search box and show every row."}},
    {"scene.toggle", {"Expand or collapse Scene", "Hierarchy", "Show or hide Scene's children."}},
    {"section.general", {"Show General", "View", "Show the General property section."}},
    {"section.display", {"Show Display", "View", "Show the Display property section."}},
    {"section.items", {"Show Items", "View", "Show the editable items table."}},
    {"table.done", {"Finish editing name", "Items", "Return focus to the name cell."}},
    {"help.items", {"Toggle Items help", "Help", "Open or close the Items help topic."}},
    {"help.editing", {"Toggle Text editing help", "Help", "Open or close the Text editing help topic."}},
    {"notice.dismiss.result", {"Dismiss result notice", "View", "Close the notice about the last edit."}},
    {"notice.dismiss.feedback", {"Dismiss error notice", "View", "Close the notice about an edit that failed."}},
    {"visibility.inherited", {"Inherited", "Visibility", "Set the shown item's visibility."}},
    {"visibility.visible", {"Visible", "Visibility", "Set the shown item's visibility."}},
    {"visibility.hidden", {"Hidden", "Visibility", "Set the shown item's visibility."}},
    {"purpose.default", {"Default", "Purpose", "Set the shown item's purpose."}},
    {"purpose.render", {"Render", "Purpose", "Set the shown item's purpose."}},
    {"purpose.proxy", {"Proxy", "Purpose", "Set the shown item's purpose."}},
    {"purpose.guide", {"Guide", "Purpose", "Set the shown item's purpose."}},
    {"palette.open", {"Show all commands", "View", "Open the command palette."}},
    {"menubar.edit", {"Edit menu", "View", "Open or close the menu bar's Edit menu."}},
    {"menubar.item", {"Item menu", "View", "Open or close the menu bar's Item menu."}},
    {"menubar.view", {"View menu", "View", "Open or close the menu bar's View menu."}},
    {"menubar.help", {"Help menu", "View", "Open or close the menu bar's Help menu."}},
    {"submenu.panels", {"Panels menu", "View", "Open or close the View menu's Panels submenu."}},
    {"dock.reset",
     {"Reset panel layout", "View", "Put the Hierarchy back beside the Inspector and close the Performance panel."}},
    {"dock.show.hierarchy",
     {"Show Hierarchy panel", "View", "Show the Hierarchy tab, opening the panel where it was."}},
    {"dock.show.inspector",
     {"Show Inspector panel", "View", "Show the Inspector tab, opening the panel where it was."}},
    {"dock.show.performance",
     {"Show Performance panel", "View", "Open the Performance panel beside the Inspector, or show its tab."}},
    {"dock.close.hierarchy", {"Close Hierarchy panel", "View", "Close the Hierarchy; Show opens it where it was."}},
    {"dock.close.inspector", {"Close Inspector panel", "View", "Close the Inspector; Show opens it where it was."}},
    {"dock.close.performance",
     {"Close Performance panel", "View", "Close the Performance panel; Show opens it where it was."}},
    {"performance.capture",
     {"Toggle profiling capture", "Performance", "Start or stop recording the Inspector's frame times."}},
    {"performance.pause",
     {"Pause or resume performance display", "Performance", "Hold the shown frames while recording continues."}},
    {"performance.clear", {"Clear frame history", "Performance", "Drop the recorded frames and the selection."}},
    {"performance.older", {"Select older frame", "Performance", "Select the frame before the selected one."}},
    {"performance.newer", {"Select newer frame", "Performance", "Select the frame after the selected one."}},
    {"performance.latest", {"Select latest frame", "Performance", "Select the newest shown frame."}},
    {"palette.search", {"Search commands", "View", "Edit the command palette's query."}},
    {"palette.close", {"Close command palette", "View", "Close the command palette without running a command."}},
    {"palette.active", {"Highlight palette command", "View", "Make another command the palette's active row."}},
    {"material.search", {"Search materials", "Material", "Edit the Material field's query."}},
    {"material.toggle", {"Open or close materials", "Material", "Show or hide the Material list."}},
    {"material.active", {"Highlight material", "Material", "Make another material the Material list's active one."}},
    {"menu.close", {"Close item actions", "View", "Close the open item actions menu."}},
    {"menu.context", {"Show item actions here", "View", "Open the selected item's actions where they were asked for."}},
    {"item.texture", {"Edit texture path", "Texture", "Edit the shown item's texture path."}},
    {"item.texture.browse", {"Choose texture file", "Texture", "Open a file chooser for the shown item's texture."}},
    {"check.start",
     {"Check items", "Hierarchy", "Check every item for likely mistakes, showing progress below the Hierarchy."}},
    {"check.cancel", {"Cancel item check", "Hierarchy", "Stop the running item check."}},
    {"check.close", {"Close check results", "Hierarchy", "Hide the finished item check's results."}},
};
// The commands the palette offers, in the order an empty query lists them, with the shortcut text it
// shows. Commands that need a gesture or a typed value, such as item.move or the text fields, stay out.
const std::vector<PaletteCommand> palette_commands{
    {"edit.undo", "Ctrl+Z"},    {"edit.redo", "Ctrl+Y"},  {"item.rename"},          {"item.enabled"},
    {"item.shadows"},           {"item.reset"},           {"item.texture.browse"},  {"hierarchy.select_all", "Ctrl+A"},
    {"hierarchy.clear_search"}, {"scene.toggle"},         {"section.general"},      {"section.display"},
    {"section.items"},          {"dock.reset"},           {"dock.show.hierarchy"},  {"dock.show.inspector"},
    {"dock.show.performance"},  {"dock.close.hierarchy"}, {"dock.close.inspector"}, {"dock.close.performance"},
    {"performance.capture"},    {"performance.pause"},    {"performance.clear"},    {"check.start"},
    {"check.cancel"},           {"check.close"},          {"visibility.inherited"}, {"visibility.visible"},
    {"visibility.hidden"},      {"purpose.default"},      {"purpose.render"},       {"purpose.proxy"},
    {"purpose.guide"},          {"help.items"},           {"help.editing"},
};
CommandRegistry command_registry(const ValidationContext& context) {
    std::vector<CommandDescriptor> descriptors;
    CommandBindings bindings;
    for (const auto& action : context.actions) {
        CommandDescriptor descriptor{action, action};
        if (const auto text = command_texts.find(action); text != command_texts.end())
            descriptor = {action, text->second.label, text->second.description, text->second.category};
        descriptors.push_back(std::move(descriptor));
        bindings.emplace(action, action);
    }
    // Node-free typed drop command: move a Scene child before or after another Hierarchy row.
    descriptors.push_back(
        {.id = "item.move",
         .label = "Move item",
         .parameters = {
             {.name = "item", .type = CommandParameterType::object_id},
             {.name = "target", .type = CommandParameterType::object_id},
             {.name = "placement", .type = CommandParameterType::enumeration, .choices = {"before", "after"}}}});
    // Node-free typed drop command: copy one item's Display color onto another.
    descriptors.push_back({.id = "item.color",
                           .label = "Copy display color",
                           .parameters = {{.name = "item", .type = CommandParameterType::object_id},
                                          {.name = "from", .type = CommandParameterType::object_id}}});
    // Node-free typed command: set an item's texture path, as the file chooser's answer does.
    descriptors.push_back({.id = "item.texture.choose",
                           .label = "Set texture file",
                           .description = "Set an item's texture path, as the file chooser does.",
                           .category = "Texture",
                           .parameters = {{.name = "item", .type = CommandParameterType::object_id},
                                          {.name = "path", .type = CommandParameterType::string}}});
    // Node-free typed drop command: move a panel onto a stack's tabs or beside it, as a tab drop does.
    std::vector<std::string> panel_keys;
    for (const auto& [key, title] : panel_titles) panel_keys.push_back(key);
    descriptors.push_back(
        {.id = "dock.move",
         .label = "Move panel",
         .description = "Move a panel into another panel group, or beside a group on one side.",
         .category = "View",
         .parameters = {{.name = "panel", .type = CommandParameterType::enumeration, .choices = panel_keys},
                        {.name = "target", .type = CommandParameterType::string},
                        {.name = "placement", .type = CommandParameterType::enumeration, .choices = dock_placements}}});
    // Node-free: open the command palette, as Ctrl+Shift+P or F1 does.
    const auto& open = command_texts.at("palette.open");
    descriptors.push_back({"palette.open", open.label, open.description, open.category});
    return take(CommandRegistry::create(std::move(descriptors), std::move(bindings)));
}
CommandStates command_states(const ValidationContext& context) {
    CommandStates states;
    for (const auto& action : context.actions) states.emplace(action, CommandState{true});
    states.emplace("item.move", CommandState{true});
    states.emplace("item.color", CommandState{true});
    states.emplace("item.texture.choose", CommandState{true});
    states.emplace("palette.open", CommandState{true});
    states.emplace("dock.move", CommandState{true});
    return states;
}
// Undo and Redo are enabled by the candidate's own history. A filtered Hierarchy hides rows between
// the visible ones, so reordering waits for Clear search.
CommandStates view_states(CommandStates states, const State& state) {
    const auto& history = state.history;
    states["edit.undo"] = history.can_undo() ? CommandState{true} : CommandState{false, false, "Nothing to undo."};
    states["edit.redo"] = history.can_redo() ? CommandState{true} : CommandState{false, false, "Nothing to redo."};
    if (searching(state)) states["item.move"] = {false, false, "Clear the search to reorder items."};
    if (state.search.text.empty()) states["hierarchy.clear_search"] = {false, false, "The search is empty."};
    if (state.palette) states["palette.open"] = {false, false, "The command palette is open."};
    if (state.dock == default_dock()) states["dock.reset"] = {false, false, "The panels are in their default layout."};
    for (const auto& [key, title] : panel_titles)
        if (!dock_panel_open(state.dock, key)) states["dock.close." + key] = {false, false, "The panel is closed."};
    if (!state.editing_table_name) states["table.done"] = {false, false, "No table name is being edited."};
    if (state.section != "items")
        for (const auto& item : state.items) {
            states["table.edit." + item.id] = {false, false, "Show Items to edit this cell."};
            states["table.enabled." + item.id] = {false, false, "Show Items to edit this cell."};
        }
    const bool running = state.check && state.check->running();
    if (running) states["check.start"] = {false, false, "Items are being checked."};
    if (!running) states["check.cancel"] = {false, false, "No item check is running."};
    if (!state.check || running) states["check.close"] = {false, false, "No item check results are shown."};
    for (const auto* key : notice_keys)
        if (!state.notice(key))
            states[std::string("notice.dismiss.") + key] = {false, false, "No such notice is shown."};
    return states;
}
// The palette's rows for the committed query, ranked by search_palette, and its active row: the
// remembered command while it still matches, otherwise the first enabled match, otherwise the first.
struct PaletteView {
    std::vector<PaletteEntry> entries;
    std::optional<std::string> active;
    const PaletteEntry* entry(std::string_view id) const {
        const auto found = std::find_if(entries.begin(), entries.end(),
                                        [&](const PaletteEntry& entry) { return entry.command.descriptor.id == id; });
        return found == entries.end() ? nullptr : &*found;
    }
};
bool runnable(const PaletteEntry& entry) { return entry.command.state.enabled && !entry.needs_arguments; }
PaletteView palette_view(const State& state, const CommandSnapshot& commands) {
    PaletteView view{take(search_palette(commands, palette_commands, state.palette_query.text)), {}};
    if (state.palette_active && view.entry(*state.palette_active))
        view.active = state.palette_active;
    else if (const auto first = std::find_if(view.entries.begin(), view.entries.end(), runnable);
             first != view.entries.end())
        view.active = first->command.descriptor.id;
    else if (!view.entries.empty())
        view.active = view.entries.front().command.descriptor.id;
    return view;
}
// The Breadcrumb steps from Scene, the root, to the shown item, named by their current display names. Every
// other item is Scene's child, so an item's path is Scene and the item; Scene's own path is Scene alone. An item
// whose name was erased shows its ID, as the Selected button does. The Breadcrumb ends names that do not fit with
// an ellipsis, so the path stays one line.
std::vector<ui::BreadcrumbItem> item_path(const State& state) {
    const auto text = [](const Item& item) { return item.name.text.empty() ? item.id : item.name.text; };
    const auto& root = state.items.front();
    const auto& shown = state.item();
    if (shown.id == root.id) return {{root.id, text(root)}};
    return {{root.id, text(root), "select." + root.id}, {shown.id, text(shown)}};
}
// Feedback fades instead of flipping. Hover, press and focus feedback eases out quickly; rows and tabs also
// ease their text color, selection elevation and drag fade; toggles move their fill a little more slowly.
// Rows and tabs also glide to a new place, as a presentation transform that hit testing and semantics follow.
constexpr Transition control_motion{
    {.background = true, .border_color = true, .outline = true}, .12f, Easing::ease_out};
constexpr Transition row_motion{{.opacity = true,
                                 .background = true,
                                 .border_color = true,
                                 .color = true,
                                 .box_shadow = true,
                                 .outline = true,
                                 .layout = true},
                                .16f,
                                Easing::ease_out};
constexpr Transition toggle_motion{{.background = true}, .18f, Easing::ease_in_out};
// `dragged` is the Hierarchy drag the runtime presents, which dims its source and marks its insertion point.
StyleSheet appearance(const State& state, const std::optional<ui::CollectionDrag>& dragged) {
    const StyleDeclarations bare_field{.min_height = 0.f,
                                       .border = Edges{},
                                       .padding = Edges{},
                                       .background = Color{0, 0, 0, 0},
                                       .corner_radius = 0.f};
    StyleSheet sheet{
        {{StyleSelector::of_class("control"),
          {.min_height = 32.f,
           .border = Edges{1, 1, 1, 1},
           .padding = Edges{6, 10, 6, 10},
           .background = Color{1, 1, 1, 1},
           .border_color = Color{.65f, .72f, .83f, 1},
           .corner_radius = 6.f,
           .transition = control_motion}},
         {StyleSelector::of_class("control", {.hover = true}), {.background = Color{.9f, .94f, 1, 1}}},
         {StyleSelector::of_class("control", {.active = true}), {.background = Color{.8f, .87f, .98f, 1}}},
         {StyleSelector::of_class("control", {.focus = true}),
          {.border_color = Color{.2f, .4f, .85f, 1}, .outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}}}},
         {StyleSelector::of_class("control", {.disabled = true}),
          {.background = Color{.94f, .95f, .97f, 1}, .color = Color{.45f, .49f, .56f, 1}}},
         // A text, number or vector input's own control frame holds its values, so the default field frames inside
         // it are removed.
         {StyleSelector::of_class("control::field"), bare_field},
         {StyleSelector::of_class("control::component::field"), bare_field},
         // Toast buttons reserve a transparent border for their focus color.
         {StyleSelector::of_class("notice-button"),
          {.min_height = 24.f,
           .border = Edges{1, 1, 1, 1},
           .border_color = Color{0, 0, 0, 0},
           .transition = control_motion}},
         {StyleSelector::of_class("notice-button", {.hover = true}), {.background = Color{.9f, .94f, 1, 1}}},
         {StyleSelector::of_class("notice-button", {.active = true}), {.background = Color{.8f, .87f, .98f, 1}}},
         {StyleSelector::of_class("notice-button", {.focus = true}),
          {.border_color = Color{.2f, .4f, .85f, 1}, .outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}}}},
         {StyleSelector::of_class("section-title"), {.text = {.size = 14.f}, .color = Color{.32f, .4f, .54f, 1}}},
         {StyleSelector::of_class("muted"), {.text = {.size = 12.f}, .color = Color{.32f, .4f, .54f, 1}}},
         {StyleSelector::of_id("name"), {.box_shadow = BoxShadow{{0, 1}, 4, {.18f, .22f, .38f, .2f}, true}}},
         {StyleSelector::of_id("actions"),
          {.background = Color{.2f, .34f, .67f, 1}, .color = Color{1, 1, 1, 1}, .transition = control_motion}},
         {StyleSelector::of_id("actions", {.hover = true}), {.background = Color{.16f, .28f, .56f, 1}}},
         {StyleSelector::of_id("actions", {.active = true}), {.background = Color{.12f, .22f, .46f, 1}}},
         {StyleSelector::of_id("actions", {.focus = true}),
          {.border_color = Color{.55f, .72f, 1, 1}, .outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}}}},
         {StyleSelector::of_id("enabled"),
          {.background = state.item().enabled ? Color{.88f, .94f, 1, 1} : Color{1, 1, 1, 1}}},
         // A name longer than its row ends with an ellipsis; the name editor and semantics have all of it.
         {StyleSelector::of_class("hierarchy::label"), {.shrink = 1.f, .text_overflow = TextOverflow::ellipsis}},
         {StyleSelector::of_id("hierarchy-title"), {.text = {.size = 14.f}, .color = Color{.32f, .4f, .54f, 1}}},
         // The search box keeps a fixed height, so the tree below takes the rest of the pane.
         {StyleSelector::of_id("search"),
          {.height = Dimension::points(search_height), .padding = Edges{5, 6, 5, 10}, .corner_radius = 16.f}},
         {StyleSelector::of_id("search-clear"),
          {.height = Dimension::points(20),
           .background = Color{.9f, .94f, 1, 1},
           .corner_radius = 10.f,
           .color = Color{.32f, .4f, .54f, 1}}},
         {StyleSelector::of_id("amount-track"), {.corner_radius = 4.f}},
         {StyleSelector::of_id("scale-decrease"),
          {.height = Dimension::points(20), .background = Color{.9f, .94f, 1, 1}, .corner_radius = 4.f}},
         {StyleSelector::of_id("scale-increase"),
          {.height = Dimension::points(20), .background = Color{.9f, .94f, 1, 1}, .corner_radius = 4.f}},
         {StyleSelector::of_id("amount-fill"), {.corner_radius = 4.f}},
         {StyleSelector::of_id("amount-thumb"), {.corner_radius = 4.f}},
         {StyleSelector::of_id("shadows-track"), {.transition = toggle_motion}},
         {StyleSelector::of_id("shadows-thumb"),
          {.position = Position::absolute,
           .left = state.item().shadows ? 17.f : 3.f,
           .top = 3.f,
           .transition = Transition{{.left = true}, .18f, Easing::ease_in_out}}},
         {StyleSelector::of_class("popup"),
          {.border = Edges{1, 1, 1, 1},
           .padding = Edges{8, 8, 8, 8},
           .gap = 4.f,
           .background = Color{1, 1, 1, 1},
           .border_color = Color{.65f, .72f, .83f, 1},
           .corner_radius = 8.f,
           .box_shadow = BoxShadow{{0, 3}, 6, {.18f, .22f, .38f, .18f}}}}}};
    auto row = [&](std::string id) {
        sheet.rules.push_back({StyleSelector::of_id(id),
                               {.align = Align::center,
                                .min_height = 30.f,
                                .border = Edges{1, 1, 1, 1},
                                .border_color = Color{0, 0, 0, 0},
                                .corner_radius = 6.f,
                                .transition = row_motion}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.hover = true}), {.background = Color{.9f, .94f, 1, 1}}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.active = true}), {.background = Color{.8f, .87f, .98f, 1}}});
        // A focused row stacks above a raised selected neighbor, so its shadow never covers the focus ring.
        sheet.rules.push_back({StyleSelector::of_id(id, {.focus = true}),
                               {.border_color = Color{.2f, .4f, .85f, 1},
                                .z_index = 2,
                                .outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}, 4.f, 2.f}}});
        // While a Display color is dragged, every row a drop could recolor shows a light blue border inside
        // its box, and the row under the pointer adds a dashed ring outside it.
        sheet.rules.push_back(
            {StyleSelector::of_id(id, {.drop_target = true}), {.border_color = Color{.45f, .62f, .95f, 1}}});
        sheet.rules.push_back({StyleSelector::of_id(std::move(id), {.drop_over = true}),
                               {.outline = Outline{2.f, 0.f, {.2f, .4f, .85f, 1}, 4.f, 3.f}}});
    };
    for (const auto& item : state.items) row("hierarchy-item-" + item.id);
    // Position components share the control decoration; the Grid label column already names the vector.
    sheet.rules.push_back({StyleSelector::of_id("position-label"), {.display = Display::none}});
    for (const auto* axis : {"x", "y", "z"}) {
        const auto id = std::string("position-") + axis;
        sheet.rules.push_back({StyleSelector::of_id(id),
                               {.min_height = 32.f,
                                .border = Edges{1, 1, 1, 1},
                                .padding = Edges{6, 6, 6, 6},
                                .background = Color{1, 1, 1, 1},
                                .border_color = Color{.65f, .72f, .83f, 1},
                                .corner_radius = 6.f,
                                .transition = control_motion}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.hover = true}), {.background = Color{.9f, .94f, 1, 1}}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.active = true}), {.background = Color{.8f, .87f, .98f, 1}}});
        sheet.rules.push_back(
            {StyleSelector::of_id(id, {.focus = true}),
             {.border_color = Color{.2f, .4f, .85f, 1}, .outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}}}});
        sheet.rules.push_back(
            {StyleSelector::of_id(id + "-label"), {.text = {.size = 12.f}, .color = Color{.32f, .4f, .54f, 1}}});
    }
    for (const auto& key : state.selection.keys) {
        const auto selected = "hierarchy-item-" + key;
        // A selected row is raised: its elevation shadow falls on the next row and stays above that row's hover
        // fill. A following selected row is raised too and covers it, so a selected run reads as one block.
        sheet.rules.push_back({StyleSelector::of_id(selected),
                               {.background = Color{.2f, .34f, .67f, 1},
                                .color = Color{1, 1, 1, 1},
                                .z_index = 1,
                                .box_shadow = BoxShadow{{0, 2}, 6, {.12f, .22f, .46f, .35f}}}});
        sheet.rules.push_back(
            {StyleSelector::of_id(selected, {.hover = true}), {.background = Color{.16f, .28f, .56f, 1}}});
        sheet.rules.push_back(
            {StyleSelector::of_id(selected, {.active = true}), {.background = Color{.12f, .22f, .46f, 1}}});
        sheet.rules.push_back(
            {StyleSelector::of_id(selected, {.focus = true}), {.border_color = Color{.55f, .72f, 1, 1}}});
    }
    if (dragged)
        // The dragged row fades as one offscreen layer, like a snapshot of itself: its fill covers its own
        // elevation shadow and label, instead of each showing through the others.
        sheet.rules.push_back({StyleSelector::of_id("hierarchy-item-" + dragged->source),
                               {.opacity = .45f, .composition = Composition::layer}});
    if (dragged && dragged->target) {
        // A two-unit inset band on the target row's top or bottom edge marks the insertion point.
        const float edge = dragged->target->placement == DropPlacement::before ? 2.f : -2.f;
        sheet.rules.push_back({StyleSelector::of_id("hierarchy-item-" + dragged->target->key),
                               {.box_shadow = BoxShadow{{0, edge}, 0, {.2f, .4f, .85f, 1}, true}}});
    }
    for (const auto* split : dock_splits(state.dock)) {
        const auto id = split_id(split->key) + "-handle";
        sheet.rules.push_back({StyleSelector::of_id(id),
                               {.border = split->axis == DockAxis::horizontal ? Edges{0, 2, 0, 2} : Edges{2, 0, 2, 0},
                                .border_color = Color{.95f, .95f, .98f, 1},
                                .transition = control_motion}});
        sheet.rules.push_back(
            {StyleSelector::of_id(id, {.hover = true}), {.border_color = Color{.65f, .75f, .94f, 1}}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.active = true}), {.border_color = Color{.2f, .4f, .85f, 1}}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.focus = true}), {.border_color = Color{.2f, .4f, .85f, 1}}});
    }
    // Panel tabs share the section tabs' feedback.
    for (const auto* stack : dock_stacks(state.dock))
        for (const auto& panel : stack->panels) {
            const auto id = std::string(dock_id) + "-stack-" + stack->key + "-tab-" + panel;
            sheet.rules.push_back(
                {StyleSelector::of_id(id),
                 {.color = panel == stack->active ? Color{.12f, .26f, .6f, 1} : Color{.32f, .4f, .54f, 1},
                  .transition = row_motion}});
            sheet.rules.push_back({StyleSelector::of_id(id, {.hover = true}), {.background = Color{.9f, .94f, 1, 1}}});
            sheet.rules.push_back(
                {StyleSelector::of_id(id, {.active = true}), {.background = Color{.8f, .87f, .98f, 1}}});
            sheet.rules.push_back(
                {StyleSelector::of_id(id, {.focus = true}), {.outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}}}});
        }
    sheet.rules.push_back({StyleSelector::of_id("visibility-title"), {.display = Display::none}});
    for (const auto& [key, label] : visibility_choices) {
        const auto id = "visibility-option-" + key;
        sheet.rules.push_back({StyleSelector::of_id(id),
                               {.align = Align::center,
                                .min_height = 26.f,
                                .border = Edges{1, 1, 1, 1},
                                .padding = Edges{2, 8, 2, 6},
                                .border_color = Color{0, 0, 0, 0},
                                .corner_radius = 6.f,
                                .transition = row_motion}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.hover = true}), {.background = Color{.9f, .94f, 1, 1}}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.active = true}), {.background = Color{.8f, .87f, .98f, 1}}});
        sheet.rules.push_back(
            {StyleSelector::of_id(id, {.focus = true}),
             {.border_color = Color{.2f, .4f, .85f, 1}, .outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}}}});
    }
    sheet.rules.push_back(
        {StyleSelector::of_id("visibility-option-" + state.item().visibility), {.color = Color{.12f, .26f, .6f, 1}}});
    // Breadcrumb steps before the shown item are blue links with the controls' feedback; the shown item, the
    // current location, stays plain text.
    for (const auto& step : item_path(state)) {
        if (step.action.empty()) continue;
        const auto id = "path-" + step.key;
        sheet.rules.push_back({StyleSelector::of_id(id), {.transition = control_motion}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.hover = true}), {.background = Color{.9f, .94f, 1, 1}}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.active = true}), {.background = Color{.8f, .87f, .98f, 1}}});
        sheet.rules.push_back(
            {StyleSelector::of_id(id, {.focus = true}),
             {.border_color = Color{.2f, .4f, .85f, 1}, .outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}}}});
    }
    // Tabs carry their own bottom indicator; the application adds feedback that leaves it intact.
    const auto section_tab = [&](const std::string& key) {
        const auto id = "sections-tab-" + key;
        sheet.rules.push_back(
            {StyleSelector::of_id(id), {.color = Color{.32f, .4f, .54f, 1}, .transition = row_motion}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.hover = true}), {.background = Color{.9f, .94f, 1, 1}}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.active = true}), {.background = Color{.8f, .87f, .98f, 1}}});
        sheet.rules.push_back(
            {StyleSelector::of_id(id, {.focus = true}), {.outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}}}});
    };
    for (const auto& [key, label] : sections) section_tab(key);
    section_tab("items");
    sheet.rules.push_back(
        {StyleSelector::of_id("sections-tab-" + state.section), {.color = Color{.12f, .26f, .6f, 1}}});
    // While the property card scrolls, the section tabs hold at the Inspector's top edge until the sections leave,
    // on an opaque strip raised above the properties passing under it.
    sheet.rules.push_back({StyleSelector::of_id("sections-list"),
                           {.background = Color{.95f, .97f, 1, 1},
                            .corner_radius = 6.f,
                            .position = Position::sticky,
                            .top = std::optional<float>{0.f},
                            .z_index = std::int32_t{1}}});
    if (state.section == "items") {
        sheet.rules.push_back({StyleSelector::of_id("name-label"), {.display = Display::none}});
        for (const auto* id : {"sections", "sections-panel"})
            sheet.rules.push_back({StyleSelector::of_id(id), {.min_height = 0.f, .grow = 1.f, .shrink = 1.f}});
        for (const auto& item : state.items) {
            const auto name_cell = ui::table_cell_id("items", item.id, "name");
            sheet.rules.push_back(
                {StyleSelector::of_id(name_cell, {.hover = true}), {.background = Color{.9f, .94f, 1, 1}}});
            sheet.rules.push_back({StyleSelector::of_id(name_cell, {.focus = true}),
                                   {.outline = Outline{1.5f, 0.f, {.2f, .4f, .85f, 1}}}});
            // Selected rows take the table's selected fill; every row shows hover and focus feedback.
            const auto row_id = "items-item-" + item.id;
            sheet.rules.push_back(
                {StyleSelector::of_id(row_id, {.hover = true}), {.background = Color{.94f, .96f, 1, 1}}});
            sheet.rules.push_back(
                {StyleSelector::of_id(row_id, {.focus = true}), {.outline = Outline{1.5f, 0.f, {.2f, .4f, .85f, 1}}}});
            const auto toggle = "items-enabled-" + item.id;
            sheet.rules.push_back(
                {StyleSelector::of_id(toggle, {.hover = true}), {.background = Color{.9f, .94f, 1, 1}}});
            sheet.rules.push_back(
                {StyleSelector::of_id(toggle, {.focus = true}), {.outline = Outline{1.5f, 0.f, {.2f, .4f, .85f, 1}}}});
        }
    }
    sheet.rules.push_back(
        {StyleSelector::of_id("texture-status"), {.text = {.size = 12.f}, .color = Color{.7f, .2f, .16f, 1}}});
    for (const auto* arrow : {"purpose-arrow", "material-arrow"})
        sheet.rules.push_back({StyleSelector::of_id(arrow), {.color = Color{.32f, .4f, .54f, 1}}});
    // The Display color panel controls carry the shared solid focus outline; their fills stay unchanged.
    for (const auto* id : {"display-color-area", "display-color-hue"})
        sheet.rules.push_back(
            {StyleSelector::of_id(id, {.focus = true}), {.outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}}}});
    for (const auto& [key, label] : purpose_choices) row("purpose-option-" + key);
    for (const auto& [key, label] : material_choices) row("material-option-" + key);
    // Help headers share the row feedback; markers are muted and open topics keep their lines compact.
    for (const auto& topic : help_topics) {
        row("help-header-" + topic.key);
        sheet.rules.push_back({StyleSelector::of_id("help-header-" + topic.key), {.padding = Edges{0, 6, 0, 6}}});
        sheet.rules.push_back({StyleSelector::of_id("help-marker-" + topic.key),
                               {.text = {.size = 12.f}, .color = Color{.32f, .4f, .54f, 1}}});
        sheet.rules.push_back(
            {StyleSelector::of_id("help-panel-" + topic.key), {.padding = Edges{0, 0, 0, 8}, .gap = 4.f}});
    }
    // Help links darken on hover and carry the shared focus outline.
    sheet.rules.push_back({StyleSelector::of_class("help-link"), {.corner_radius = 2.f}});
    sheet.rules.push_back(
        {StyleSelector::of_class("help-link", {.hover = true}), {.color = Color{.12f, .26f, .6f, 1}}});
    sheet.rules.push_back(
        {StyleSelector::of_class("help-link", {.focus = true}), {.outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}}}});
    sheet.rules.push_back(
        {StyleSelector::of_id("purpose-label-" + state.item().purpose), {.color = Color{.12f, .26f, .6f, 1}}});
    sheet.rules.push_back(
        {StyleSelector::of_id("material-label-" + state.item().material), {.color = Color{.12f, .26f, .6f, 1}}});
    // The chosen material's chip is two columns wide; the swatch Grid's dense placement backfills any hole it leaves.
    sheet.rules.push_back({StyleSelector::of_id("material-chip-" + state.item().material),
                           {.background = Color{.88f, .93f, 1, 1},
                            .border_color = Color{.2f, .4f, .85f, 1},
                            .grid_column_span = std::uint16_t{2}}});
    // Brushed metal's chip shows a conic sheen in place of its fill: light and darker steel grays alternate
    // every eighth of a turn around its center, ending where they began so no seam shows. Hover brightens the
    // sheen, as hover lightens the plain chips' fill.
    const auto sheen = [](float light, float dark) {
        std::vector<GradientStop> stops;
        for (int i = 0; i <= 8; ++i) {
            const float value = i % 2 ? dark : light;
            stops.push_back({i / 8.f, {value - .03f, value - .015f, value, 1}});
        }
        return ConicGradient{.start_angle = 20, .stops = std::move(stops)};
    };
    sheet.rules.push_back(
        {StyleSelector::of_id("material-chip-brushed_metal"), {.background_gradient = sheen(.96f, .78f)}});
    sheet.rules.push_back({StyleSelector::of_id("material-chip-brushed_metal", {.hover = true}),
                           {.background_gradient = sheen(1, .86f)}});
    for (const auto* menu : {"actions-menu", "item-menu"}) {
        sheet.rules.push_back({StyleSelector::of_id(std::string(menu) + "-title"),
                               {.text = {.size = 12.f}, .color = Color{.32f, .4f, .54f, 1}}});
        for (const auto* command : {"rename", "enabled"}) row(std::string(menu) + "-item-" + command);
    }
    // Menu bar triggers show hover and focus feedback; the open one takes the bar's open fill. Menu rows
    // share the item menus' rows, and disabled commands dim their label.
    sheet.rules.push_back({StyleSelector::of_class("menu-trigger"), {.transition = control_motion}});
    sheet.rules.push_back(
        {StyleSelector::of_class("menu-trigger", {.hover = true}), {.background = Color{.9f, .94f, 1, 1}}});
    sheet.rules.push_back({StyleSelector::of_class("menu-trigger", {.focus = true}),
                           {.outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}}}});
    const auto bar_row = [&](const std::string& id) {
        row(id);
        sheet.rules.push_back({StyleSelector::of_id(id, {.disabled = true}), {.color = Color{.55f, .6f, .68f, 1}}});
    };
    for (const auto& menu : bar_menus)
        for (const auto* command : menu.commands) {
            const auto id = std::string("menubar-") + menu.key + "-menu-item-" + command;
            bar_row(id);
            // A submenu item's rows share the style; its arrow is muted like other secondary text.
            if (const auto* submenu = bar_submenu(command)) {
                sheet.rules.push_back(
                    {StyleSelector::of_id(std::string("menubar-") + menu.key + "-menu-arrow-" + command),
                     {.color = Color{.32f, .4f, .54f, 1}}});
                for (const auto* nested : submenu->commands) bar_row(id + "-menu-item-" + nested);
            }
        }
    // Palette rows: the active row's fill comes from the palette itself; others show hover feedback and
    // disabled rows dim their label.
    sheet.rules.push_back(
        {StyleSelector::of_id("palette-panel"),
         {.border = Edges{1, 1, 1, 1},
          .border_color = Color{.65f, .72f, .83f, 1},
          // A floating panel casts a Gaussian shadow, pulled in so it shows below rather than
          // around the panel, over a tight contact shadow that keeps its edge crisp.
          .box_shadow = BoxShadow{.offset = {0, 8}, .color = {.12f, .16f, .3f, .3f}, .blur = 24, .spread = -4},
          .extra_shadows = std::vector{BoxShadow{.offset = {0, 1}, .color = {.12f, .16f, .3f, .25f}, .blur = 3}}}});
    for (const auto& declared : palette_commands) {
        const auto id = "palette-list-item-" + declared.command;
        sheet.rules.push_back(
            {StyleSelector::of_id(id), {.min_height = 28.f, .corner_radius = 6.f, .transition = row_motion}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.hover = true}), {.background = Color{.94f, .96f, 1, 1}}});
        sheet.rules.push_back({StyleSelector::of_id(id, {.disabled = true}), {.color = Color{.55f, .6f, .68f, 1}}});
    }
    return sheet;
}
// The command palette's rows and detail line. A row is disabled while its command is, or when it
// needs arguments the palette does not collect; the detail names the active command's description or
// why it cannot run.
// A chip naming a dragged Hierarchy row or panel tab, like the row or tab lifted off the window.
ui::Element drag_chip(std::string id, Point pointer, std::string name) {
    auto label = ui::Text(std::move(name), {.id = id + "-label"});
    return ui::DragPreview(pointer, {std::move(label)},
                           {.node = {.id = std::move(id),
                                     .style = {.overflow = Overflow::clip,
                                               .max_width = 220.f,
                                               .border = Edges{1, 1, 1, 1},
                                               .padding = Edges{4, 10, 4, 10},
                                               .background = Color{1, 1, 1, .94f},
                                               .border_color = Color{.55f, .68f, .92f, 1},
                                               .corner_radius = 6.f,
                                               .text = {.size = 13.f},
                                               .color = Color{.16f, .22f, .34f, 1},
                                               .box_shadow = BoxShadow{{0, 4}, 10, {.12f, .22f, .46f, .3f}}}}});
}
// Every material as a chip that chooses it, below the Display rows. The chips repeat 112-unit-minimum columns
// across the Inspector panel's width, so they reflow as the docked panel or the window resizes. The chosen chip
// spans two columns, and dense placement moves a later chip into a row end it would leave empty.
ui::Element material_swatches() {
    std::vector<ui::Element> chips;
    for (const auto& [key, label] : material_choices)
        chips.push_back(
            ui::Button(label, "material." + key, {.node = {.id = "material-chip-" + key, .classes = {"control"}}}));
    return ui::Grid(std::move(chips),
                    {.id = "material-swatches",
                     .style = {.grid_auto_rows = std::optional<GridTrack>{GridTrack{}},
                               .grid_auto_flow = GridAutoFlow::dense,
                               .grid_fill_columns = std::optional<GridTrack>{GridTrack::fraction(1, 112)},
                               .column_gap = 4.f,
                               .row_gap = 4.f}});
}

// The preview of the active drag, if any. Only one drag is active at a time.
std::optional<ui::Element> drag_preview(const State& state, const std::optional<ui::CollectionDrag>& row,
                                        const std::optional<ui::DockDrag>& tab,
                                        const std::optional<ui::TypedDrag>& color, const Item& shown) {
    if (row) {
        const auto item = std::find_if(state.items.begin(), state.items.end(),
                                       [&](const Item& entry) { return entry.id == row->source; });
        if (item != state.items.end()) return drag_chip("hierarchy-drag-preview", row->position, item->name.text);
    }
    if (tab) {
        const auto title = std::find_if(panel_titles.begin(), panel_titles.end(),
                                        [&](const auto& entry) { return entry.first == tab->panel; });
        if (title != panel_titles.end()) return drag_chip("dock-drag-preview", tab->position, title->second);
    }
    if (color)
        return ui::DragPreview(color->position, {},
                               {.node = {.id = "color-drag-preview",
                                         .style = {.width = Dimension::points(20),
                                                   .height = Dimension::points(20),
                                                   .border = Edges{2, 2, 2, 2},
                                                   .background = to_color(shown.color),
                                                   .border_color = Color{1, 1, 1, 1},
                                                   .corner_radius = 6.f,
                                                   .box_shadow = BoxShadow{{0, 2}, 6, {.12f, .22f, .46f, .35f}}}}});
    return std::nullopt;
}
ui::Element Palette(const State& state, const CommandSnapshot& commands) {
    const auto shown = palette_view(state, commands);
    std::vector<ui::CommandPaletteItem> items;
    for (const auto& entry : shown.entries) {
        const auto& descriptor = entry.command.descriptor;
        items.push_back(
            {descriptor.id, descriptor.label, descriptor.category, entry.shortcut, descriptor.id, !runnable(entry)});
    }
    std::string detail;
    if (const auto* active = shown.active ? shown.entry(*shown.active) : nullptr) {
        const auto& state = active->command.state;
        detail = runnable(*active)               ? active->command.descriptor.description
                 : active->needs_arguments       ? "This command needs arguments."
                 : state.disabled_reason.empty() ? "This command is not available now."
                                                 : state.disabled_reason;
    }
    return ui::CommandPalette("Command palette", state.palette_query, "palette.search", std::move(items), shown.active,
                              {.node = {.id = "palette"},
                               .panel = {.style = {.background = Color{.96f, .98f, 1, .78f}, .backdrop_blur = 12.f}},
                               .search = {.classes = {"control"}},
                               .open = state.palette,
                               .detail = std::move(detail),
                               // The runtime routes the palette's keys through these commands.
                               .actions = {.close = "palette.close", .active = "palette.active"}});
}
// The Items tab: Scene and its children as a TreeTable, sharing the Hierarchy's selection, Scene's disclosure and
// select.<id> commands. Name cells edit in place; Enabled cells hold a checkbox.
ui::Element ItemsTable(const State& state) {
    const auto purpose = [](std::string_view key) {
        for (const auto& [choice, label] : purpose_choices)
            if (choice == key) return label;
        return std::string(key);
    };
    std::vector<ui::TreeTableRow> rows;
    for (const auto& item : state.items) {
        ui::DataGridCell name{item.name.text};
        if (state.editing_table_name && state.selected == item.id)
            name.editor = ui::TextInput(
                "Name", item.name, "item.name",
                {.node = {.id = "name",
                          .classes = {"control"},
                          .style = {.overflow = Overflow::clip, .min_height = 26.f, .padding = Edges{2, 6, 2, 6}}},
                 .show_selection_details = false});
        else
            name.activate = "table.edit." + item.id;
        const std::string enabled = item.enabled ? "On" : "Off";
        rows.push_back({item.id,
                        {std::move(name),
                         {enabled,
                          {},
                          ui::Checkbox(enabled, item.enabled, "table.enabled." + item.id,
                                       {.node = {.id = "items-enabled-" + item.id,
                                                 .style = {.padding = Edges{3, 4, 3, 4}, .corner_radius = 4.f}}})},
                         {purpose(item.purpose)},
                         {ui::format_number(item.scale)}},
                        "select." + item.id});
    }
    // Scene is items[0] and every other item is its child.
    auto scene = std::move(rows.front());
    scene.toggle_action = "scene.toggle";
    scene.expanded = state.expanded;
    scene.children.assign(std::make_move_iterator(rows.begin() + 1), std::make_move_iterator(rows.end()));
    std::vector<ui::TreeTableRow> tree;
    tree.push_back(std::move(scene));
    return ui::TreeTable(
        "Items", ui::MultipleSelection{state.selection.keys},
        {{"name", "Name"},
         {"enabled", "Enabled", GridTrack::points(88)},
         {"purpose", "Purpose", GridTrack::points(80)},
         {"scale", "Scale", GridTrack::points(64)}},
        std::move(tree),
        {.node = {.id = "items",
                  .style = {.min_height = 0.f,
                            .border = Edges{1, 1, 1, 1},
                            .grow = 1.f,
                            .shrink = 1.f,
                            .background = Color{1, 1, 1, 1},
                            .border_color = Color{.72f, .8f, .92f, 1},
                            .corner_radius = 6.f}},
         .cell = {.min_height = 36.f, .border = Edges{0, 0, 1, 0}, .border_color = Color{.86f, .89f, .94f, 1}},
         .selected = {.background = Color{.9f, .94f, 1, 1}}});
}
// `row_drag`, `tab_drag` and `color_drag` are the states the runtime stages the Hierarchy's reorder drag, the panel tab
// drag and the Display color drag on.
ui::Element Form(const State& state, const Signal<std::optional<ui::CollectionDrag>>& row_drag,
                 const Signal<std::optional<ui::DockDrag>>& tab_drag,
                 const Signal<std::optional<ui::TypedDrag>>& color_drag, Size viewport, const CommandSnapshot& snapshot,
                 const PerformanceShown& performance) {
    const float height = std::max(100.f, viewport.height - 72 - menu_bar_height - status_bar_height);
    const auto& item = state.item();
    const bool show_items = state.section == "items";
    const auto control = [](const char* id) { return ui::Props{.id = id, .classes = {"control"}}; };
    const std::vector<ui::MenuItem> commands{{"rename", "Edit display name", "item.rename"},
                                             {"enabled", "Toggle enabled", "item.enabled"}};
    const auto popup = [&](const char* id, OpenMenu kind) {
        return ui::PopupProps{.node = {.id = id, .classes = {"popup"}, .style = {.width = Dimension::points(220)}},
                              .open = state.menu == kind};
    };
    // The property card is generated from the reflected schema. Only the Enabled caption is authored:
    // it carries a status mark beside its Label.
    std::map<std::string, ui::Element, std::less<>> captions;
    captions.emplace(
        "enabled",
        ui::Row({ui::Column(
                     {}, {.id = "enabled-indicator",
                          .style = {.width = Dimension::points(8),
                                    .aspect_ratio = 1.f,
                                    .background = item.enabled ? Color{.15f, .6f, .4f, 1} : Color{.55f, .6f, .68f, 1},
                                    .background_shape = FillShape::ellipse,
                                    .transition =
                                        Transition{{.background = true, .transform = true}, .18f, Easing::ease_in_out},
                                    .transform = item.enabled ? BoxTransform{} : BoxTransform{{1, 1}, {.75f, .75f}}}}),
                 ui::Label("Enabled", "enabled", {.id = "enabled-caption", .classes = {"muted"}})},
                {.style = {.align = Align::center, .gap = 4.f}}));
    const auto open = state.menu == OpenMenu::purpose    ? std::optional<std::string>("purpose")
                      : state.menu == OpenMenu::color    ? std::optional<std::string>("display-color")
                      : state.menu == OpenMenu::material ? std::optional<std::string>("material")
                                                         : std::nullopt;
    // Popup layers are composed under the root, after the item menus.
    auto fields = show_items
                      ? ui::PropertyFieldParts{}
                      : take(ui::PropertyFields(
                            item_schema, observe(item),
                            {.section = state.section,
                             .control_classes = {"control"},
                             .popup = {.classes = {"popup"}},
                             .open = open,
                             .queries = {{"material", state.material_query}},
                             .active = state.material_active,
                             .hint_classes = {"muted"},
                             .captions = std::move(captions),
                             // The Slider track spans the control column; Visibility choices
                             // share a line when the column allows and wrap in narrow panes.
                             .styles = {{"amount", {.padding = Edges{6, 0, 6, 0}}},
                                        {"visibility",
                                         {.direction = FlexDirection::row, .flex_wrap = FlexWrap::wrap, .gap = 4.f}}},
                             .max_field_height = 160.f,
                             .statuses = {{"texture", state.texture_status}}}));
    if (!show_items && state.section == "display") fields.rows.emplace_back(material_swatches());
    std::vector<ui::TabOption> tabs;
    for (const auto& [key, label] : sections) tabs.push_back({key, label, "section." + key});
    tabs.push_back({"items", "Items", "section.items"});
    auto panel =
        show_items ? ItemsTable(state)
                   // Below 360 units, as in a narrow window or a pane resized narrow, each caption sits above its
                   // control instead of beside it.
                   : ui::PropertyGrid(std::move(fields.rows),
                                      {.node = {.id = "properties",
                                                .style = {.width_layouts =
                                                              std::vector<WidthLayout>{
                                                                  {.below = 360, .display = Display::flex, .gap = 6.f}},
                                                          .row_gap = 12.f}},
                                       .caption_column = GridTrack{.maximum = 72},
                                       .control_column = GridTrack::fraction(1, 202),
                                       .caption_classes = {"muted"}});
    auto section_tabs = ui::Tabs("Property sections", state.section, std::move(tabs), {std::move(panel)},
                                 {.node = {.id = "sections", .style = {.gap = 12.f}}});
    std::vector<ui::Element> card{
        // The path from Scene to the shown item; an ancestor step selects that item.
        // Every step reserves a transparent border for the focus color, so the current one lines up.
        ui::Breadcrumb("Item path", item_path(state),
                       {.node = {.id = "path"},
                        .item = {.style = {.border = Edges{1, 1, 1, 1},
                                           .border_color = Color{0, 0, 0, 0},
                                           .text_overflow = TextOverflow::ellipsis}}}),
        // Names the shown item and how many others are selected; activating it keeps the selection. It is as wide
        // as its label, wrapping no narrower than its min-content width in a narrow pane, instead of stretching across the card.
        ui::Button("Selected: " + item.id +
                       (state.selection.keys.size() > 1 ? " +" + std::to_string(state.selection.keys.size() - 1) : ""),
                   "selection.show",
                   {.node = {.id = "selected", .classes = {"control"}, .style = {.width = Dimension::fit_content()}}})};
    if (!show_items) card.push_back(std::move(section_tabs));
    // Straddles the card's top edge without moving the card's flow content; painted last, above it.
    if (modified(item))
        card.push_back(ui::Text("Modified", {.id = "modified-badge",
                                             .style = {.padding = Edges{1, 8, 1, 8},
                                                       .background = Color{.2f, .4f, .85f, 1},
                                                       .corner_radius = 9.f,
                                                       .text = {.size = 11.f, .line_height = 16.f},
                                                       .color = Color{1, 1, 1, 1},
                                                       .position = Position::absolute,
                                                       .top = std::optional<float>{-9.f},
                                                       .right = std::optional<float>{12.f}}}));
    std::vector<ui::AccordionSection> help;
    for (const auto& topic : help_topics) {
        std::vector<ui::Element> lines;
        for (std::size_t n = 0; n < topic.lines.size(); ++n)
            lines.push_back(
                ui::RichText(topic.lines[n],
                             {.node = {.id = "help-" + topic.key + "-" + std::to_string(n + 1), .classes = {"muted"}},
                              .link = {.classes = {"help-link"}}}));
        help.push_back({topic.key, topic.label, "help." + topic.key, state.help_open.contains(topic.key), false,
                        std::move(lines)});
    }
    // The menu bar spans the top of the window; its menus are the first popup layers.
    std::vector<ui::MenuBarMenu> menus;
    for (const auto& menu : bar_menus) {
        std::vector<ui::MenuBarItem> items;
        for (const auto* command : menu.commands) {
            const auto* submenu = bar_submenu(command);
            if (!submenu) {
                items.push_back({command, command_texts.at(command).label, command});
                continue;
            }
            std::vector<ui::MenuBarItem> nested;
            for (const auto* entry : submenu->commands) nested.push_back({entry, command_texts.at(entry).label, entry});
            items.push_back({command, submenu->label, command, false, std::move(nested)});
        }
        menus.push_back({menu.key, menu.label, std::string("menubar.") + menu.key, std::move(items)});
    }
    const bool bar_open = state.menu == OpenMenu::bar;
    std::vector<std::string> open_submenus;
    if (bar_open && !state.bar_submenu.empty()) open_submenus.push_back(state.bar_submenu);
    auto bar = ui::MenuBar("Application menu", std::move(menus),
                           {.node = {.id = "menubar",
                                     .style = {.height = Dimension::points(menu_bar_height),
                                               .border = Edges{0, 0, 1, 0},
                                               .padding = Edges{0, 6, 0, 6},
                                               .gap = 2.f,
                                               .background = Color{1, 1, 1, 1},
                                               .border_color = Color{.8f, .85f, .93f, 1}}},
                            .trigger = {.classes = {"menu-trigger"}},
                            .menu = {.classes = {"popup"}, .style = {.min_width = 200.f}},
                            .open = bar_open ? std::optional(state.bar_menu) : std::nullopt,
                            .submenus = std::move(open_submenus)});
    std::vector<ui::Element> layers = std::move(bar.menus);
    // The runtime routes both item menus: closing runs menu.close, and opening at a position menu.context.
    layers.push_back(ui::Menu("Item actions", "actions", commands, popup("actions-menu", OpenMenu::actions),
                              {.close = "menu.close"}));
    layers.push_back(ui::ContextMenu("Item actions", "selected", state.position, commands,
                                     popup("item-menu", OpenMenu::context),
                                     {.close = "menu.close", .open = "menu.context"}));
    for (auto& layer : fields.layers) layers.push_back(std::move(layer));
    // The Spacer keeps the item tools at the trailing edge of the header. The toolbar centers its tools;
    // its Separators stretch on their own to span the tools' height.
    // Narrow windows leave out the heading, which the window title repeats, so every tool stays visible.
    std::vector<ui::Element> header;
    if (viewport.width >= heading_min_width)
        header.push_back(ui::Text("Hierarchy / Inspector",
                                  {.id = "heading", .style = {.text = {.size = 20.f, .line_height = 24.f}}}));
    header.push_back(ui::Spacer({.id = "header-space"}));
    header.push_back(
        ui::Toolbar("Item tools",
                    {ui::Button("Item actions", "menu.open", {.node = control("actions")}),
                     ui::VerticalSeparator({.id = "tools-separator"}),
                     ui::Button("Rename", "item.rename", {.node = control("tool-rename"), .icon = tool_icon("rename")}),
                     ui::Button("Reset", "item.reset", {.node = control("tool-reset"), .icon = tool_icon("reset")}),
                     ui::VerticalSeparator({.id = "history-separator"}),
                     ui::Button("Undo", "edit.undo", {.node = control("tool-undo"), .icon = tool_icon("undo")}),
                     ui::Button("Redo", "edit.redo", {.node = control("tool-redo"), .icon = tool_icon("redo")})},
                    {.id = "item-tools"}));
    // The search box filters the Hierarchy below it; hidden selected items stay selected.
    auto rows = hierarchy_items(state);
    auto shown = shown_selection(state, rows);
    const bool empty = rows.empty();
    std::vector<ui::Element> tree{ui::TreeView("Hierarchy", ui::MultipleSelection{std::move(shown)}, std::move(rows),
                                               {.node = {.id = "hierarchy",
                                                         .classes = {"hierarchy"},
                                                         .style = {.border = Edges{1, 1, 1, 1},
                                                                   .padding = Edges{8, 8, 8, 8},
                                                                   .gap = 4.f,
                                                                   .background = Color{1, 1, 1, 1},
                                                                   .border_color = Color{.8f, .85f, .93f, 1},
                                                                   .corner_radius = 10.f}},
                                                // The runtime routes row drags; a drop requests item.move.
                                                .reorder = ui::CollectionReorder{row_drag, "item.move"}})};
    std::vector<ui::Element> pane{
        ui::SearchBox("Search hierarchy", state.search, "hierarchy.search",
                      {.node = {.id = "search", .classes = {"control"}}, .placeholder = "Filter items"})};
    // Without matches the empty tree box shows why, over the place the rows would take.
    if (empty)
        tree.push_back(ui::Text("No items match.", {.id = "hierarchy-empty",
                                                    .classes = {"muted"},
                                                    .style = {.padding = Edges{40, 9, 9, 9},
                                                              .stack_horizontal = Align::start,
                                                              .stack_vertical = Align::start}}));
    pane.push_back(
        ui::Stack(std::move(tree), {.id = "hierarchy-area", .style = {.min_height = 0.f, .grow = 1.f, .shrink = 1.f}}));
    // Item check status below the tree: progress and Cancel while it runs, then its results and Close.
    if (const auto& check = state.check) {
        std::vector<ui::Element> status;
        const auto total = std::to_string(check->order.size());
        if (check->running()) {
            // While the amount is unknown a Spinner turns; then a ProgressBar with the same ID shows how much
            // is done. Cancel stays on the row below, after the count, which wraps in narrow panes.
            std::vector<ui::Element> row;
            if (check->collecting) {
                status.push_back(ui::Spinner("Collecting items", check->spin, {.node = {.id = "check-progress"}}));
                row.push_back(ui::Spacer({}));
            } else {
                status.push_back(
                    ui::ProgressBar("Checking items", check->progress(), {.node = {.id = "check-progress"}}));
                row.push_back(ui::Text(std::to_string(check->checked) + " of " + total + " items",
                                       {.id = "check-count",
                                        .classes = {"muted"},
                                        .style = {.min_width = 0.f, .grow = 1.f, .shrink = 1.f}}));
            }
            row.push_back(ui::Button("Cancel", "check.cancel", {.node = control("check-cancel")}));
            status.push_back(ui::Row(std::move(row), {.style = {.align = Align::center, .gap = 8.f}}));
        } else {
            const auto count = check->issues.size();
            // The summary takes the width Close leaves and wraps in narrow panes.
            status.push_back(
                ui::Row({ui::Text(check_summary(*check),
                                  {.id = "check-result", .style = {.min_width = 0.f, .grow = 1.f, .shrink = 1.f}}),
                         ui::Button("Close", "check.close", {.node = control("check-close")})},
                        {.style = {.align = Align::center, .gap = 8.f}}));
            // Each issue row selects its item, so the Inspector shows the setting to fix.
            for (std::size_t i = 0; i < std::min(count, check_shown_issues); ++i) {
                const auto& issue = check->issues[i];
                status.push_back(ui::Button(
                    issue.message, "select." + issue.item,
                    {.node = {.id = "check-issue-" + std::to_string(i), .classes = {"control", "check-issue"}}}));
            }
            if (count > check_shown_issues)
                status.push_back(ui::Text("+" + std::to_string(count - check_shown_issues) + " more",
                                          {.id = "check-more", .classes = {"muted"}}));
        }
        pane.push_back(ui::Column(std::move(status), {.id = "check-status",
                                                      .style = {.border = Edges{1, 1, 1, 1},
                                                                .padding = Edges{8, 8, 8, 8},
                                                                .gap = 6.f,
                                                                .background = Color{1, 1, 1, 1},
                                                                .border_color = Color{.8f, .85f, .93f, 1},
                                                                .corner_radius = 10.f}}));
    }
    // The Hierarchy and the Inspector are docked panels; their tabs name them.
    std::vector<ui::DockPanel> panels;
    panels.push_back(
        {"hierarchy",
         "Hierarchy",
         "dock.show.hierarchy",
         {ui::Column(std::move(pane), {.id = "hierarchy-pane",
                                       .style = {.min_height = 0.f, .gap = search_gap, .grow = 1.f, .shrink = 1.f}})},
         "dock.close.hierarchy"});
    const ui::Props inspector_props{
        .id = "inspector",
        .style = {.min_height = 0.f, .padding = Edges{0, 6, 0, 6}, .gap = 12.f, .grow = 1.f, .shrink = 1.f}};
    auto inspector =
        show_items
            ? ui::Column({std::move(section_tabs)}, inspector_props)
            : ui::ScrollView({ui::Column(std::move(card),
                                         {.id = "item-card",
                                          .style = {.border = Edges{1, 1, 1, 1},
                                                    .padding = Edges{12, 12, 12, 12},
                                                    .gap = 12.f,
                                                    .border_color = Color{.72f, .8f, .92f, 1},
                                                    .corner_radius = 12.f,
                                                    .background_gradient =
                                                        RadialGradient{.center = {.25f, .2f},
                                                                       .radius = {.85f, .95f},
                                                                       .stops = {{0, {.96f, .99f, 1, 1}},
                                                                                 {.42f, {.84f, .92f, 1, 1}},
                                                                                 {1, {.98f, .9f, .98f, 1}}}},
                                                    .box_shadow = BoxShadow{{0, 4}, 8, {.18f, .22f, .38f, .18f}}}}),
                              ui::HorizontalSeparator({.id = "help-separator"}),
                              ui::Accordion(std::move(help), {.node = {.id = "help"}})},
                             inspector_props);
    panels.push_back({"inspector", "Inspector", "dock.show.inspector", {std::move(inspector)}, "dock.close.inspector"});
    // The Performance panel joins the layout on request and composes only while its tab is shown.
    std::vector<ui::Element> observation;
    if (panel_shown(state.dock, "performance")) {
        std::vector<ui::Element> fonts{
            ui::Text("Fonts", {.id = "performance-fonts-heading", .style = {.text = {.weight = 700}}})};
        if (performance.fonts.texts) { // Once observed.
            fonts.push_back(ui::Text(fonts_status(performance.fonts), {.id = "performance-fonts-status"}));
            std::vector<ui::TableRow> faces;
            for (const auto& face : performance.fonts.faces)
                faces.push_back({std::to_string(faces.size()),
                                 {face.name, std::to_string(face.glyphs), std::to_string(face.fallback)}});
            fonts.push_back(ui::Table("Faces of the shown text",
                                      {{"face", "Face", GridTrack::fraction()},
                                       {"glyphs", "Glyphs", GridTrack::points(80)},
                                       {"fallback", "As fallback", GridTrack::points(100)}},
                                      std::move(faces), {.node = {.id = "performance-fonts"}}));
        } else
            fonts.push_back(ui::Text("No text observed yet.", {.id = "performance-fonts-status"}));
        observation.push_back(ui::ScrollView(
            {take(ui::PerformancePanel(performance.snapshot, {.node = {.id = "performance"},
                                                              .command = std::string(performance_command),
                                                              .capacity = performance_frames,
                                                              .width = 400,
                                                              .capturing = performance.capturing,
                                                              .paused = performance.paused,
                                                              .inclusive = true,
                                                              .selected = performance.selected,
                                                              .button = {.classes = {"control"}}})),
             ui::Column(std::move(fonts), {.id = "performance-fonts-view", .style = {.gap = 8.f}})},
            {.id = "performance-view",
             .style = {.min_height = 0.f, .padding = Edges{0, 6, 0, 6}, .gap = 12.f, .grow = 1.f, .shrink = 1.f}}));
    }
    if (dock_panel_stack(state.dock, "performance"))
        panels.push_back(
            {"performance", "Performance", "dock.show.performance", std::move(observation), "dock.close.performance"});
    const auto tab = tab_drag.read();
    const auto dropping = tab && tab->target ? tab : std::nullopt;
    std::vector<ui::Element> content{
        std::move(bar.bar),
        ui::Column(
            // The heading's larger text shares its baseline with the item tools' labels.
            {ui::Row(std::move(header), {.style = {.align = Align::baseline, .gap = 16.f}}),
             ui::DockSpace("Panels", state.dock, std::move(panels),
                           {.node = {.id = std::string(dock_id), .style = {.height = Dimension::points(height)}},
                            .limits = pane_limits,
                            .vertical_limits = stacked_limits,
                            .resize_action = "dock.resize",
                            .indicator = dropping ? std::optional{dropping->target->indicator} : std::nullopt,
                            // The runtime routes panel tab drags; a drop requests dock.move.
                            .rearrange = ui::DockRearrange{tab_drag, "dock.move"}})},
            {.id = "workspace",
             .style = {.min_height = 0.f, .padding = Edges{12, 12, 12, 12}, .gap = 16.f, .grow = 1.f, .shrink = 1.f}}),
        // The status bar keeps the window's bottom edge, below the workspace it reports on.
        ui::StatusBar("Status", status_items(state), {.node = {.id = "status"}, .item = {.classes = {"muted"}}})};
    // Notices sit in the bottom-right corner above the workspace and the status bar; popups and the palette
    // cover them.
    {
        std::vector<ui::Toast> toasts;
        for (const auto& notice : state.notices)
            toasts.push_back({notice.key, notice.message, notice.severity, notice.entry ? "Undo" : "",
                              notice.entry ? "edit.undo" : "", "notice.dismiss." + notice.key});
        content.push_back(ui::ToastStack(
            std::move(toasts),
            {.node = {.id = "notices",
                      .style = {.bottom = std::optional{status_bar_height + 16},
                                .child_presence = ChildPresence{{.18f, Easing::ease_out}, {.15f, Easing::ease_in}}}},
             .button = {.classes = {"notice-button"}}}));
    }
    for (auto& layer : layers) content.push_back(std::move(layer));
    // The active drag's preview follows the pointer beside it, out of the way of the targets, and above
    // the popups: a dragged Hierarchy row or panel tab shows its name, a dragged Display color a swatch.
    if (auto preview = drag_preview(state, row_drag.read(), tab, color_drag.read(), item))
        content.push_back(std::move(*preview));
    // The palette is the root's only Modal, after every popup.
    content.push_back(Palette(state, snapshot));
    return ui::Column(std::move(content), {.id = "application",
                                           .style = {.overflow = Overflow::clip,
                                                     .height = Dimension::points(viewport.height),
                                                     .background = Color{.95f, .95f, .98f, 1},
                                                     .text = {.size = 14.f},
                                                     .color = Color{.16f, .22f, .34f, 1}}});
}
// The runtime's accepted presentation as the Inspector observes and paints it: the runtime's tree, styles, layout,
// inspection and commands, with the host's text editing paint over them. Valid until the next runtime call.
struct View {
    struct MotionFrame {
        std::vector<ResolvedStyle> styles;
        LayoutResult layout;
        InspectionSnapshot inspection;
    };
    CommandSnapshot commands;
    // The runtime's accepted tree, styles and layout, borrowed until the next sync. The runtime holds them validated,
    // so the host's own dispatchers and paint do not check them again.
    const UiTree* tree = nullptr;
    StyleView styles;
    const LayoutResult* layout = nullptr;
    InspectionSnapshot inspection;
    UiDrawList paint;
    std::vector<TextEditingPaint> editing; // Painted with `paint`; presentation repaints it with eased styles.
    std::optional<NodeHandle> focused;
    std::optional<MotionFrame> motion;
    const LayoutResult& presented_layout() const { return motion ? motion->layout : *layout; }
    StyleView presented_styles() const { return motion ? StyleView(motion->styles) : styles; }
    const InspectionSnapshot& presented_inspection() const { return motion ? motion->inspection : inspection; }
    // Hit testing and semantics follow the presented frame, eased geometry included.
    HitTestInput hit() const { return {tree, presented_styles(), &presented_layout()}; }
    SemanticInput semantic() const { return {tree, presented_styles(), &presented_layout(), focused}; }
    const LayoutBox& box(std::string_view id) const {
        const auto node = tree->find(id);
        const auto& boxes = presented_layout().boxes;
        const auto found =
            std::find_if(boxes.begin(), boxes.end(), [&](const LayoutBox& box) { return node == box.node; });
        require(found != boxes.end(), "Inspector control has no layout");
        return *found;
    }
    Point center(std::string_view id) const {
        const auto rect = box(id).visual_bounds();
        return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
    }
    bool contains(NodeHandle owner, NodeHandle node) const {
        if (owner == node) return true;
        for (const auto child : tree->children(owner))
            if (contains(child, node)) return true;
        return false;
    }
    // Center of a control that a pointer press can actually reach; scrolled-out or covered targets fail.
    Point reachable(std::string_view id) const {
        const auto point = center(id);
        const auto target = take(hit_test(hit(), point)).target;
        if (!(target && contains(*tree->find(id), *target)))
            throw std::runtime_error("Pointer target is clipped or covered: " + std::string(id));
        return point;
    }
};
// The focused text field's selection under its presented text and its caret above it, or, while a
// composition is open, the preedit underlined with the caret at the preedit caret. Fields without
// focus present no editing state.
std::vector<TextEditingPaint> editing_paint(const View& view, const LayoutResult& layout, StyleView styles,
                                            const State& state, std::optional<NodeHandle> focused, TextShaper& text) {
    for (const auto field : all_text_fields) {
        if (!focused || focused != view.tree->find(info(field).id)) continue;
        const auto value = view.tree->find(std::string(info(field).id) + "-value");
        if (!value) return {};
        const auto found = std::find_if(layout.boxes.begin(), layout.boxes.end(),
                                        [&](const LayoutBox& box) { return box.node == *value; });
        if (found == layout.boxes.end() || !found->visible) return {};
        const auto shown = take(display_text_edit(text_field(state, field)));
        auto carets =
            layout_text_carets(text, shown.text, styles[value->index].text, {found->content_box().size.width});
        if (!carets) return {};
        TextEditingPaint paint{*value};
        if (shown.composing) {
            paint.selection = preedit_underlines(*carets.value, shown.preedit_begin, shown.preedit_end, shown.clauses);
            paint.selection_color = {.2f, .4f, .85f, .9f};
        } else {
            paint.selection = carets.value->range(shown.anchor, shown.caret);
        }
        paint.caret = carets.value->caret(shown.caret);
        paint.caret_color = {.1f, .12f, .16f, 1};
        return {std::move(paint)};
    }
    return {};
}
struct TextService final : TextShaper {
    inspector_text::CellTextShaper cells;
    TextShaper& delegate; // The cells, or the real fonts of a --fonts run, borrowed for the App's life.
    bool reject = false;
    explicit TextService(TextShaper* fonts) : delegate(fonts ? *fonts : cells) {}
    TextService(const TextService&) = delete;
    TextService& operator=(const TextService&) = delete;
    Result<TextMetrics> measure(std::string_view text, const TextStyle& style,
                                const TextConstraints& constraints) override {
        if (reject)
            return {std::nullopt,
                    {{"inspector_measurement", Severity::error, "/text", "Injected measurement rejection"}}};
        return delegate.measure(text, style, constraints);
    }
    Result<GlyphRun> shape(std::string_view text, const TextStyle& style, const TextConstraints& constraints) override {
        return delegate.shape(text, style, constraints);
    }
    std::optional<std::uint64_t> shaping_revision() const override {
        return reject ? std::nullopt : delegate.shaping_revision();
    }
    std::vector<FontId> face_stack(const TextStyle& style) const override { return delegate.face_stack(style); }
};
// One host-normalized IME step for the focused text editor; UTF-8 bytes only.
using ImeStep = ui::ImeStep;
// A pointer scrub of one numeric field: move from the value the scrub started at and accept.
struct NumberScrub {
    double origin = 0;
    int steps = 0;
};
// Apply and step accept a valid draft and replace it with canonical text (caret at the end, next revision), and
// revert restores the accepted value's; an invalid draft rejects apply and step and stays as typed.
std::vector<Diagnostic> apply_number(Item& item, std::size_t field,
                                     const std::variant<ui::NumberAdjust, NumberScrub>& request) {
    auto& draft = number_draft(item, field);
    auto& value = number_value(item, field);
    const auto range = number_fields[field].range;
    if (const auto* scrub = std::get_if<NumberScrub>(&request)) {
        auto next = ui::step_number(range, scrub->origin, scrub->steps);
        if (!next) return std::move(next.diagnostics);
        value = *next.value;
    } else if (const auto& adjust = std::get<ui::NumberAdjust>(request);
               adjust.kind != ui::NumberAdjust::Kind::revert) {
        auto parsed = ui::parse_number(range, draft.text);
        if (!parsed) return std::move(parsed.diagnostics);
        value = *parsed.value;
        if (adjust.kind == ui::NumberAdjust::Kind::step) value = take(ui::step_number(range, value, adjust.steps));
    }
    draft.text = ui::format_number(value);
    draft.anchor = draft.caret = draft.text.size();
    ++draft.revision;
    return {};
}
// What an accepted Reset or Display color drop changed, by the items' display names.
std::string result_message(const State& state, std::string_view command, const CommandArguments& arguments) {
    const auto name = [&](std::string_view id) {
        const auto found =
            std::find_if(state.items.begin(), state.items.end(), [&](const Item& item) { return item.id == id; });
        return found == state.items.end() ? std::string(id) : found->name.text;
    };
    if (command == "item.color")
        return "Copied " + name(std::get<CommandObjectId>(arguments.at("from")).value) + "'s Display color to " +
               name(std::get<CommandObjectId>(arguments.at("item")).value) + ".";
    const auto count = state.selection.keys.size();
    if (count <= 1) return "Reset " + name(state.selected) + "'s properties.";
    return "Reset " + std::to_string(count) + " items' properties.";
}
// The descriptors of the Inspector's commands: one per action of the context, named by command_texts, then the
// node-free typed commands.
std::vector<CommandDescriptor> command_descriptors(const ValidationContext& context) {
    std::vector<CommandDescriptor> descriptors;
    for (const auto& action : context.actions) {
        CommandDescriptor descriptor{action, action};
        if (const auto text = command_texts.find(action); text != command_texts.end())
            descriptor = {action, text->second.label, text->second.description, text->second.category};
        descriptors.push_back(std::move(descriptor));
    }
    // Node-free typed drop command: move a Scene child before or after another Hierarchy row.
    descriptors.push_back(
        {.id = "item.move",
         .label = "Move item",
         .parameters = {
             {.name = "item", .type = CommandParameterType::object_id},
             {.name = "target", .type = CommandParameterType::object_id},
             {.name = "placement", .type = CommandParameterType::enumeration, .choices = {"before", "after"}}}});
    // Node-free typed drop command: copy one item's Display color onto another.
    descriptors.push_back({.id = "item.color",
                           .label = "Copy display color",
                           .parameters = {{.name = "item", .type = CommandParameterType::object_id},
                                          {.name = "from", .type = CommandParameterType::object_id}}});
    // Node-free typed command: set an item's texture path, as the file chooser's answer does.
    descriptors.push_back({.id = "item.texture.choose",
                           .label = "Set texture file",
                           .description = "Set an item's texture path, as the file chooser does.",
                           .category = "Texture",
                           .parameters = {{.name = "item", .type = CommandParameterType::object_id},
                                          {.name = "path", .type = CommandParameterType::string}}});
    // Node-free typed drop command: move a panel onto a stack's tabs or beside it, as a tab drop does.
    std::vector<std::string> panel_keys;
    for (const auto& [key, title] : panel_titles) panel_keys.push_back(key);
    descriptors.push_back(
        {.id = "dock.move",
         .label = "Move panel",
         .description = "Move a panel into another panel group, or beside a group on one side.",
         .category = "View",
         .parameters = {{.name = "panel", .type = CommandParameterType::enumeration, .choices = panel_keys},
                        {.name = "target", .type = CommandParameterType::string},
                        {.name = "placement", .type = CommandParameterType::enumeration, .choices = dock_placements}}});
    // Node-free: open the command palette, as Ctrl+Shift+P or F1 does.
    const auto& open = command_texts.at("palette.open");
    descriptors.push_back({"palette.open", open.label, open.description, open.category});
    return descriptors;
}
// The Inspector's text editor whose author ID this is, if any.
std::optional<TextField> text_editor(std::string_view id) {
    for (const auto field : all_text_fields)
        if (id == info(field).id) return field;
    return std::nullopt;
}
// Whether the filtered Hierarchy shows this item's row.
bool row_shown(const State& state, std::string_view key) {
    std::function<bool(const std::vector<ui::TreeItem>&)> find = [&](const auto& level) {
        for (const auto& item : level) {
            if (item.key == key) return true;
            if (item.expanded && find(item.children)) return true;
        }
        return false;
    };
    return find(hierarchy_items(state));
}
// The outcome a runtime call reports for the last command it ran, or why it could not run one.
CommandOutcome outcome_of(const Result<ui::RuntimeUpdate>& result) {
    if (!result) return {CommandOutcomeStatus::error, {}, result.diagnostics};
    if (result.value->executions.empty()) return {};
    return result.value->executions.back().outcome;
}
// Every problem a runtime call reports: why it failed, its failed commands and its host services.
std::vector<Diagnostic> problems(const Result<ui::RuntimeUpdate>& result) {
    if (!result) return result.diagnostics;
    std::vector<Diagnostic> found = result.value->diagnostics;
    for (const auto& execution : result.value->executions)
        for (const auto& diagnostic : execution.outcome.diagnostics) found.push_back(diagnostic);
    return found;
}
// The Inspector application on the runtime facade. The runtime composes Form from the presented state, runs the
// Inspector's commands and routes the input it handles: focus and pointer routing, text editing with the clipboard
// and IME, the command palette, the menu bar, the Purpose ComboBox, the Display ColorPicker and color drag, the
// Material SearchableComboBox, the item menus, the amount Slider, numeric scrubbing, the dock splitters and panel tab
// drags, the Hierarchy row drags, wheel scrolling and caret placement. The host keeps its own shortcuts and the keys
// it maps before forwarding, such as arrows to logical navigation.
class App final {
public:
    // The accepted state, which host work changes before it presents it with refresh(); every command starts its
    // candidate from it, and it takes each state the runtime accepts.
    State state;
    ValidationContext context = action_context(state);

private:
    // The palette's own snapshot of the commands, which it searches with the candidate's command states.
    CommandRegistry registry = take(CommandRegistry::create(command_descriptors(context), [this] {
        CommandBindings bindings;
        for (const auto& action : context.actions) bindings.emplace(action, action);
        return bindings;
    }()));
    CommandStates eligibility = command_states(context);

public:
    // The menu bar and the status bar add their heights to a 960x360 workspace.
    Size viewport = default_viewport;
    TextService text;
    FaceNames face_names; // Of the fonts `text` uses; empty for the cells.
    std::uint64_t executions = 0;
    // Synchronous host services, called after dispatch and outside core traversal.
    std::function<Result<std::string>()> clipboard_read;
    std::function<std::vector<Diagnostic>(std::string_view)> clipboard_write;
    std::vector<Diagnostic> clipboard_diagnostics;
    // The host's file chooser: the chosen path, nullopt when the person cancels, or diagnostics when it
    // cannot open. Kumihimo only describes the request; the host opens its platform chooser.
    std::function<Result<std::optional<std::string>>(const ui::FileDialogRequest&)> file_dialog;
    // Whether a texture path names an existing file. Window-free runs answer from fixture_files.
    std::function<bool(std::string_view)> file_exists = [](std::string_view path) {
        return fixture_files.contains(path);
    };
    // A chooser a browse command requested, until the host opens it: the item, the request and the source of
    // the browse command, which its answer reuses.
    struct Browse {
        std::string item;
        ui::FileDialogRequest request;
        CommandSource source = CommandSource::pointer;
    };
    std::optional<Browse> browse;
    std::vector<Diagnostic> edit_diagnostics;
    // Host feedback must not depend on successfully laying out the rejected edit.
    std::string feedback;
    // Optional host resource preparation, before the runtime accepts a presentation's paint.
    std::function<std::vector<Diagnostic>(const UiDrawList&)> prepare_paint;
    std::optional<GlyphCache> glyph_cache; // Of a --fonts run, unless the host prepares with its own.
    // Host-clock presentation of the fields named by each accepted style.
    StyleTransitions transitions;
    LayoutTransitions moves; // Rows and tabs glide to their new places.
    PresenceTransitions presence;
    // Blinks the focused text field's caret in presented frames; the accepted paint always shows it.
    CaretBlink caret_blink;

private:
    // The field and the revision of its text that the caret blinks for.
    struct CaretKey {
        TextField field;
        std::uint64_t owner = 0, revision = 0;
        bool operator==(const CaretKey&) const = default;
    };
    std::optional<CaretKey> caret_shown;
    StyleSheet sheet = appearance(state, {}); // The first presentation's; later states bring their own.
    // The runtime records into the benchmark's profiler when it profiles, otherwise into the Inspector's own, which
    // the Performance panel shows and which stays off until a host starts capture.
    std::unique_ptr<ProfileClock> profile_clock;
    FrameProfiler owned_profiler = take(FrameProfiler::create());
    FrameProfiler* profiler = nullptr;
    std::chrono::microseconds double_click_time;
    ui::Runtime runtime{{.viewport = viewport,
                         .text = &text,
                         .sheet = &sheet,
                         .clipboard = {[this]() -> Result<std::string> {
                                           if (!clipboard_read)
                                               return {std::nullopt,
                                                       {{"clipboard_unavailable", Severity::error, "/clipboard",
                                                         "No clipboard read service is connected."}}};
                                           return clipboard_read();
                                       },
                                       [this](std::string_view text) -> std::vector<Diagnostic> {
                                           if (!clipboard_write)
                                               return {{"clipboard_unavailable", Severity::error, "/clipboard",
                                                        "No clipboard write service is connected."}};
                                           return clipboard_write(text);
                                       }},
                         .marks = [this](const UiTree& tree, InteractionState& marks) { mark(tree, marks); },
                         .prepare = [this](const UiDrawList& paint) -> std::vector<Diagnostic> {
                             return prepare_paint ? prepare_paint(paint) : std::vector<Diagnostic>{};
                         },
                         .profiler = profiler,
                         .double_click_time = double_click_time,
                         .text_undo = false}}; // The Inspector's own history records text with its other edits.
    // The state the runtime presents: the accepted state, or a change's candidate while it is prepared.
    Signal<std::shared_ptr<const State>> shown = runtime.state("inspector", std::make_shared<const State>(state));
    // The Hierarchy row drag the runtime routes and presents through this state.
    Signal<std::optional<ui::CollectionDrag>> row_drag = runtime.state("row_drag", std::optional<ui::CollectionDrag>{});
    // The panel tab drag the runtime routes and presents through this state.
    Signal<std::optional<ui::DockDrag>> tab_drag = runtime.state("tab_drag", std::optional<ui::DockDrag>{});
    // The Display color drag the runtime routes and presents through this state.
    Signal<std::optional<ui::TypedDrag>> color_drag = runtime.state("color_drag", std::optional<ui::TypedDrag>{});
    // What the Performance panel shows: a snapshot of the profiler, held while paused, and its selection. It stays
    // out of the items' state, so its commands make no history entries.
    Signal<std::shared_ptr<const PerformanceShown>> performance = runtime.state(
        "performance", std::make_shared<const PerformanceShown>(PerformanceShown{.capturing = profiler->enabled()}));
    std::optional<double> performance_at; // Host time of the panel's last refresh.

public:
    View view{take(CommandSnapshot::publish(registry, 1, CommandMode::production, eligibility))};

    // Prepares the glyphs of every accepted frame with this borrowed cache inside its update, whose record counts them.
    void prepare_glyphs(GlyphCache& cache) {
        prepare_paint = [this, &cache](const UiDrawList& paint) {
            return prepare_glyph_atlas(paint, cache, 1, {1}, {}, profiler).diagnostics;
        };
    }
    explicit App(std::size_t extra_items = default_extra_items, FrameProfiler* profiler = nullptr,
                 const reference_fonts::Fonts* fonts = nullptr,
                 std::chrono::microseconds double_click_time = TextPointerDispatcher::default_double_click_time)
        : text(fonts ? fonts->shaper.get() : nullptr), face_names(fonts ? fonts->faces : FaceNames{}),
          state(initial_state(extra_items)), profiler(profiler ? profiler : &owned_profiler),
          double_click_time(double_click_time) {
        if (fonts) prepare_glyphs(glyph_cache.emplace(*fonts->rasterizer));
        present_material(state);
        sheet = appearance(state, {});
        (void)shown.write(std::make_shared<const State>(state));
        // Every state the runtime presents keeps the Material field and texture status consistent and brings its
        // own style sheet; the accepted one becomes the host's.
        (void)runtime.validate(shown, [this](std::shared_ptr<const State>& value, ui::Change& change) {
            auto next = *value;
            present_material(next);
            present_texture(next);
            change.sheet(appearance(next, row_drag.read()));
            // The palette keeps its active row in view, and the Material list its active option.
            if (next.palette)
                if (const auto active = palette_view(next, palette_commands_of(next)).active)
                    change.reveal("palette-list-item-" + *active);
            if (next.material_active) change.reveal("material-option-" + *next.material_active);
            value = std::make_shared<const State>(std::move(next));
        });
        (void)runtime.on_accept(shown, [this](const std::shared_ptr<const State>& value) { state = *value; });
        // The Scene root cannot move, so dragging it leaves an ordinary press; a position that would leave the order
        // unchanged shows no insertion point. The drag brings the sheet that dims its row and marks its target.
        (void)runtime.validate(row_drag, [this](std::optional<ui::CollectionDrag>& value, ui::Change& change) {
            if (value && value->source == state.items.front().id)
                return change.fail("item_move", "The Scene root cannot move.");
            if (value && value->target && !move_index(state, value->source, *value->target)) value->target.reset();
            change.sheet(appearance(state, value));
        });
        // A Display color drag shows only the rows a drop would recolor; a drop over one copies the shown item's color
        // onto it through item.color.
        (void)runtime.validate(color_drag, [this](std::optional<ui::TypedDrag>& value, ui::Change&) {
            if (!value) return;
            if (!color_drop(state, state.selected, value->target)) value->target.reset();
            std::erase_if(value->targets,
                          [&](const DragOver& over) { return !color_drop(state, state.selected, over); });
        });
        register_commands();
        (void)runtime.drag_drop(
            {.scope = runtime.computed("color_scope", [this] { return color_scope(*shown.read()); }),
             .drag = color_drag,
             .command = "item.color",
             .arguments = [this](const ui::TypedDrag& drag) {
                 return CommandArguments{{"item", CommandObjectId{*color_drop(state, state.selected, drag.target)}},
                                         {"from", CommandObjectId{state.selected}}};
             }});
        (void)runtime.objects(runtime.computed("item_ids", [this] { return item_ids(*shown.read()); }));
        (void)take(runtime.mount([this] {
            const auto current = shown.read();
            return Form(*current, row_drag, tab_drag, color_drag, viewport, palette_commands_of(*current),
                        *performance.read());
        }));
        sync();
        settle();
    }
    App(const App&) = delete;
    App& operator=(const App&) = delete;

private:
    // The palette's command snapshot for a state: every command with that state's eligibility.
    CommandSnapshot palette_commands_of(const State& shown) const {
        return take(CommandSnapshot::publish(registry, 1, CommandMode::production, view_states(eligibility, shown),
                                             item_ids(shown)));
    }
    // Registers every Inspector command with the runtime, each running execute(); those whose state can change
    // read their eligibility and disabled reason from the presented state.
    void register_commands() {
        const auto states =
            runtime.computed("command_states", [this] { return view_states(eligibility, *shown.read()); });
        std::size_t index = 0;
        for (auto descriptor : command_descriptors(context)) {
            const auto id = descriptor.id;
            ui::Command command(id, descriptor.label);
            command.description(descriptor.description).category(descriptor.category);
            for (auto& parameter : descriptor.parameters) command.parameter(std::move(parameter));
            if (varies(id)) {
                const auto suffix = std::to_string(index++);
                // A command the states leave out is enabled.
                command.enabled(runtime.computed("enabled_" + suffix, [states, id] {
                    return states.read([&](const CommandStates& current) {
                        const auto found = current.find(id);
                        return found == current.end() || found->second.enabled;
                    });
                }));
                command.reason(runtime.computed("reason_" + suffix, [states, id] {
                    return states.read([&](const CommandStates& current) {
                        const auto found = current.find(id);
                        return found == current.end() ? std::string() : found->second.disabled_reason;
                    });
                }));
            }
            command.run([this, id](ui::Change& change) { execute(id, change); });
            (void)take(runtime.command(std::move(command)));
        }
    }
    // Whether view_states can disable the command.
    static bool varies(std::string_view id) {
        return id == "edit.undo" || id == "edit.redo" || id == "item.move" || id == "hierarchy.clear_search" ||
               id == "palette.open" || id == "dock.reset" || id.starts_with("dock.close.") || id == "table.done" ||
               id.starts_with("table.edit.") || id.starts_with("table.enabled.") || id.starts_with("check.") ||
               id.starts_with("notice.dismiss.");
    }

    // One Performance panel command: it changes the panel's state and the profiler, never the items.
    void perform(std::string_view command, ui::Change& change) {
        auto next = *performance.read();
        const auto name = command.substr(performance_command.size() + 1);
        if (name == "capture") {
            next.capturing = !next.capturing;
            change.on_accept([this, on = next.capturing] { profiler->enable(on); });
        } else if (name == "pause") {
            // Resuming shows the newest frames at once.
            next.paused = !next.paused;
            if (!next.paused) {
                next.snapshot = profiler->snapshot(performance_frames);
                next.fonts = observe_fonts();
            }
        } else if (name == "clear") {
            next.snapshot = {};
            next.selected.reset();
            change.on_accept([this] { profiler->clear(); });
        } else if (name == "latest")
            next.selected = ui::step_frame_selection(next.snapshot, std::nullopt, 0);
        else
            next.selected = ui::step_frame_selection(next.snapshot, next.selected, name == "older" ? -1 : 1);
        change.set(performance, std::make_shared<const PerformanceShown>(std::move(next)));
    }

    // One Inspector command: the candidate starts from the accepted state, takes the command's edit and
    // becomes the presented state when the runtime accepts its presentation.
    void execute(const std::string& command, ui::Change& change) {
        if (command.starts_with("performance.")) return perform(command, change);
        const auto fail = [&](std::string code, std::string path, std::string message) {
            (void)path;
            change.fail(std::move(code), std::move(message));
        };
        // A text field or numeric input activated without an edit, a resize, a color or an amount changes nothing.
        if (const auto field = text_command(command); field && !change.edited() && !edit) return;
        if (number_command(command) && !change.edited() && !change.scrub() && !change.adjust()) return;
        // A scrub steps from the draft its field presented when it started; clamped steps can repeat the accepted
        // value, and only a change runs the command.
        if (const auto field = number_command(command); field && change.scrub()) {
            const auto range = number_fields[*field].range;
            const auto origin = ui::parse_number(range, change.scrub()->origin);
            if (origin &&
                take(ui::step_number(range, *origin.value, change.scrub()->steps)) ==
                    number_value(state.item(), *field) &&
                !pending(state.item(), *field))
                return;
        }
        if (command == "dock.resize" && !change.size()) return;
        if ((command == "color.area" || command == "color.hue") && !change.color()) return;
        if (command == "material.active" && !change.active()) return;
        if (command == "menu.context" && !change.position()) return;
        if (command == "palette.active" && !change.active()) return;
        State candidate = state;
        const auto& arguments = change.arguments();
        if (command.starts_with("select.")) {
            // The gesture comes from the input that requested it; semantic activation and replay replace.
            const auto key = command.substr(7);
            const auto order = ui::selectable_keys(hierarchy_items(candidate));
            const auto next =
                select_items(order, candidate.selection, key, selection_request.value_or(SelectionGesture::replace))
                    .value_or(CollectionSelection{{key}, key});
            // The Inspector always shows an item, so toggling off the last selected row keeps it.
            if (!next.keys.empty()) {
                const auto has = [&](const std::string& id) {
                    return std::find(next.keys.begin(), next.keys.end(), id) != next.keys.end();
                };
                candidate.selection = next;
                if (has(key))
                    candidate.selected = key;
                else if (!has(candidate.selected))
                    candidate.selected = next.keys.front();
            }
        } else if (command == "hierarchy.select_all")
            candidate.selection = select_all(ui::selectable_keys(hierarchy_items(candidate)), candidate.selection);
        else if (command == "selection.show") {
        } else if (command == "scene.toggle")
            candidate.expanded = !candidate.expanded;
        else if (const auto edited = text_command(command)) {
            auto& field = text_field(candidate, *edited);
            TextEditState next;
            if (const auto* typed = change.edited())
                next = *typed;
            else {
                auto requested = edit_text(field, *edit);
                if (!requested)
                    return fail(requested.diagnostics.front().code, requested.diagnostics.front().path,
                                requested.diagnostics.front().message);
                next = std::move(*requested.value);
            }
            const bool changed = field.text != next.text;
            field = std::move(next);
            // Starting a search reveals Scene's matching children.
            if (*edited == TextField::search && !searching(state) && searching(candidate)) candidate.expanded = true;
            // A changed palette query highlights its first enabled match again.
            if (*edited == TextField::palette && changed) candidate.palette_active.reset();
            // Typing a Material query opens its list at the first match; any other popup closes.
            if (*edited == TextField::material && changed) {
                candidate.menu = OpenMenu::material;
                candidate.material_active.reset();
            }
        } else if (command.starts_with("table.edit.")) {
            candidate.selected = command.substr(std::string_view("table.edit.").size());
            candidate.selection = {{candidate.selected}, candidate.selected};
            candidate.editing_table_name = true;
        } else if (command == "table.done") {
            candidate.editing_table_name = false;
        } else if (command.starts_with("table.enabled.")) {
            const auto key = std::string_view(command).substr(std::string_view("table.enabled.").size());
            const auto item = std::find_if(candidate.items.begin(), candidate.items.end(),
                                           [&](const Item& item) { return item.id == key; });
            require(item != candidate.items.end(), "The enabled cell must name an item");
            item->enabled = !item->enabled;
        } else if (command == "item.enabled") {
            // Every selected item takes the opposite of the shown item's value.
            const bool enabled = !candidate.item().enabled;
            for (auto* item : candidate.chosen()) item->enabled = enabled;
        } else if (command.starts_with("visibility."))
            candidate.item().visibility = command.substr(11);
        else if (command.starts_with("section."))
            candidate.section = command.substr(8);
        else if (command.starts_with("help.")) {
            const auto topic = command.substr(5);
            if (!candidate.help_open.erase(topic)) candidate.help_open.insert(topic);
        } else if (command == "item.reset") {
            // Restore every property of each selected item that the schema gives a reset value, which
            // keeps the display name and notes; pending numeric drafts are discarded.
            for (auto* chosen : candidate.chosen()) {
                auto& item = *chosen;
                item.enabled = reset_value<bool>("enabled");
                item.amount = reset_value<int>("amount");
                for (std::size_t i = 0; i < number_fields.size(); ++i) {
                    auto& draft = number_draft(item, i);
                    number_value(item, i) = number_reset(i);
                    draft.text = ui::format_number(number_reset(i));
                    draft.anchor = draft.caret = draft.text.size();
                    ++draft.revision;
                }
                item.visibility = reset_value<std::string>("visibility");
                item.shadows = reset_value<bool>("shadows");
                item.purpose = reset_value<std::string>("purpose");
                item.color = reset_value<HsvColor>("display-color");
                item.material = reset_value<std::string>("material");
                if (item.texture.text != reset_value<std::string>("texture")) clear_text(item.texture);
            }
        } else if (command == "item.texture.browse") {
            // Changes nothing: once the presentation is accepted the chooser request is recorded, and the host
            // opens its chooser after dispatch returns.
        } else if (command == "item.texture.choose") {
            // The chooser's answer, or an agent's path: the named item takes it under a new revision.
            const auto& id = std::get<CommandObjectId>(arguments.at("item")).value;
            const auto item = std::find_if(candidate.items.begin(), candidate.items.end(),
                                           [&](const Item& item) { return item.id == id; });
            if (item == candidate.items.end()) return fail("item_texture", "/arguments/item", "Name an existing item.");
            auto chosen = ui::apply_file_dialog_choice(item->texture, ui::file_dialog_request(item->texture, {}),
                                                       std::get<std::string>(arguments.at("path")));
            if (!chosen)
                return fail(chosen.diagnostics.front().code, chosen.diagnostics.front().path,
                            chosen.diagnostics.front().message);
            item->texture = std::move(*chosen.value);
        } else if (command == "item.move") {
            // Arguments are validated against the descriptor and the published item IDs.
            const auto placement = std::get<std::string>(arguments.at("placement")) == "after" ? DropPlacement::after
                                                                                               : DropPlacement::before;
            if (!move_item(candidate, std::get<CommandObjectId>(arguments.at("item")).value,
                           {std::get<CommandObjectId>(arguments.at("target")).value, placement}))
                return fail("item_move", "/arguments",
                            "Move a Scene child to a different position among the Scene's children.");
        } else if (command == "item.color") {
            // Arguments are validated against the descriptor and the published item IDs.
            const auto find = [&](const std::string& name) {
                const auto& id = std::get<CommandObjectId>(arguments.at(name)).value;
                return std::find_if(candidate.items.begin(), candidate.items.end(),
                                    [&](const Item& item) { return item.id == id; });
            };
            const auto recolored = find("item"), source = find("from");
            if (recolored == source)
                return fail("item_color", "/arguments", "Copy a Display color from one item onto a different item.");
            recolored->color = source->color;
        } else if (command == "item.shadows")
            candidate.item().shadows = !candidate.item().shadows;
        else if (const auto field = number_command(command)) {
            // Typing edits the draft as the runtime edited it; other requests come from the host.
            if (const auto* typed = change.edited())
                number_draft(candidate.item(), *field) = *typed;
            else if (const auto* scrub = change.scrub()) {
                // An invalid draft cannot scrub.
                auto origin = ui::parse_number(number_fields[*field].range, scrub->origin);
                if (!origin)
                    return fail(origin.diagnostics.front().code, origin.diagnostics.front().path,
                                origin.diagnostics.front().message);
                auto rejected = apply_number(candidate.item(), *field, NumberScrub{*origin.value, scrub->steps});
                if (!rejected.empty())
                    return fail(rejected.front().code, rejected.front().path, rejected.front().message);
            } else if (const auto adjust = change.adjust()) {
                auto rejected = apply_number(candidate.item(), *field, *adjust);
                if (!rejected.empty())
                    return fail(rejected.front().code, rejected.front().path, rejected.front().message);
            }
        } else if (command == "item.amount") {
            candidate.item().amount =
                change.value().value_or(amount.value_or(std::min(100, candidate.item().amount + amount_range.step)));
        } else if (command == "dock.resize") {
            // The handle that requested it names its split: <dock>-split-<key>-handle.
            const auto prefix = split_id(""), suffix = std::string("-handle");
            auto key = change.control();
            if (!key.starts_with(prefix) || !key.ends_with(suffix))
                return fail("dock_resize", "/control", "Resize a split from its handle.");
            key = key.substr(prefix.size(), key.size() - prefix.size() - suffix.size());
            candidate.dock = take(resize_split(candidate.dock, key, *change.size()));
        } else if (command.starts_with("dock.show.")) {
            candidate.dock = show_panel(candidate.dock, command.substr(10));
        } else if (command.starts_with("dock.close.")) {
            candidate.dock = take(close_panel(candidate.dock, command.substr(11)));
        } else if (command == "dock.move") {
            // Arguments are validated against the descriptor; the target and the move against the layout.
            const auto panel = std::get<std::string>(arguments.at("panel"));
            const auto target = std::get<std::string>(arguments.at("target"));
            // A new split gives the panel half of the target group's accepted extent. A tab drop clears the drag
            // in an earlier replacement of the same call, so the geometry is the runtime's, not the host's copy.
            const auto preview = take(dock_drop_preview(
                runtime.presentation().hit(), dock_id, candidate.dock, panel, target,
                dock_placement(std::get<std::string>(arguments.at("placement"))), pane_limits.handle_size));
            if (!preview)
                return fail("dock_move", "/arguments",
                            "Move the panel into another shown panel group, or beside a group that keeps a panel.");
            candidate.dock = take(move_panel(candidate.dock, preview->move(panel)));
        } else if (command == "dock.reset") {
            candidate.dock = default_dock();
        } else if (command == "menu.open")
            candidate.menu = OpenMenu::actions;
        else if (command == "menu.close") {
            // Closes either item menu; other popups stay as they are.
            if (candidate.menu == OpenMenu::actions || candidate.menu == OpenMenu::context)
                candidate.menu = OpenMenu::none;
        } else if (command == "menu.context") {
            candidate.menu = OpenMenu::context;
            candidate.position = *change.position();
        } else if (command.starts_with("menubar.")) {
            // A trigger opens its menu, closing any other popup, or closes it while it is open.
            const auto key = command.substr(8);
            const bool open = candidate.menu == OpenMenu::bar && candidate.bar_menu == key;
            candidate.menu = open ? OpenMenu::none : OpenMenu::bar;
            candidate.bar_menu = open ? std::string() : std::string(key);
            candidate.bar_submenu.clear();
        } else if (command.starts_with("submenu.")) {
            // A submenu item opens its submenu, or closes it while it is open. Run elsewhere, such as by an
            // agent, it first opens the menu that lists it.
            const auto key = bar_menu_of(command);
            const bool open =
                candidate.menu == OpenMenu::bar && candidate.bar_menu == key && candidate.bar_submenu == command;
            candidate.menu = OpenMenu::bar;
            candidate.bar_menu = key;
            candidate.bar_submenu = open ? std::string() : std::string(command);
        } else if (command == "purpose.toggle")
            candidate.menu = candidate.menu == OpenMenu::purpose ? OpenMenu::none : OpenMenu::purpose;
        else if (command == "color.toggle")
            candidate.menu = candidate.menu == OpenMenu::color ? OpenMenu::none : OpenMenu::color;
        else if (command == "material.toggle") {
            // Opening lists every material at the shown one; closing restores the query.
            const bool opening = candidate.menu != OpenMenu::material;
            candidate.menu = opening ? OpenMenu::material : OpenMenu::none;
            candidate.material_active = candidate.item().material;
        } else if (command == "material.active") {
            // Up/Down and hover move the highlighted material; the list stays open.
            candidate.material_active = *change.active();
        } else if (command.starts_with("material.")) {
            // An accepted choice closes the list and shows the chosen material in the field.
            candidate.item().material = command.substr(9);
            candidate.menu = OpenMenu::none;
        } else if (command == "color.area" || command == "color.hue") {
            // Each accepted adjustment applies at once; the panel stays open.
            candidate.item().color = *change.color();
        } else if (command.starts_with("purpose.")) {
            // An accepted choice closes the list and returns focus to the trigger.
            candidate.item().purpose = command.substr(8);
            candidate.menu = OpenMenu::none;
        } else if (command == "edit.undo" || command == "edit.redo") {
            // Traversal applies an existing entry; it records nothing and closes the open merge.
            const bool redo = command == "edit.redo";
            auto& history = candidate.history;
            if (!(redo ? history.can_redo() : history.can_undo()))
                return fail("history_empty", "/history",
                            redo ? "There is no edit to redo." : "There is no edit to undo.");
            const auto entry = history.entries[redo ? history.cursor : history.cursor - 1];
            if (!same_content(document(candidate.items), redo ? entry->before : entry->after))
                return fail("history_mismatch", "/history", "The accepted items no longer match the edit history.");
            restore(candidate, redo ? entry->after : entry->before);
            candidate.selected = entry->selected;
            candidate.selection = entry->selection;
            candidate.section = entry->section;
            candidate.menu = OpenMenu::none;
            history.cursor = redo ? history.cursor + 1 : history.cursor - 1;
            history.open.reset();
        } else if (command == "hierarchy.clear_search") {
            clear_text(candidate.search);
        } else if (command == "check.start") {
            // Replaces finished results; advance() paces the new check from its first host frame.
            ItemCheck check;
            for (const auto& item : candidate.items) check.order.push_back(item.id);
            candidate.check = std::move(check);
        } else if (command == "check.cancel") {
            candidate.check->cancelled = true;
        } else if (command == "check.close") {
            candidate.check.reset();
        } else if (command == "palette.close") {
            // Closing runs no command; focus returns to the opener.
            candidate.palette = false;
            candidate.palette_active.reset();
            clear_text(candidate.palette_query);
        } else if (command == "palette.active") {
            // Up/Down move the active row; the palette stays open.
            candidate.palette_active = *change.active();
        } else if (command == "palette.open") {
            // Opening starts from an empty query and closes any popup; the palette takes focus.
            candidate.palette = true;
            candidate.menu = OpenMenu::none;
            candidate.palette_active.reset();
            clear_text(candidate.palette_query);
        } else if (command.starts_with("notice.dismiss.")) {
            candidate.notify(command.substr(15), std::nullopt);
        } else if (command != "item.rename")
            throw std::runtime_error("Unknown Inspector command");
        const auto* before = state.history.can_undo() ? state.history.entries[state.history.cursor - 1].get() : nullptr;
        if (command != "edit.undo" && command != "edit.redo") record(state, candidate, command, merge_key(command));
        const auto& done = candidate.history;
        const auto last = done.can_undo() ? done.entries[done.cursor - 1] : nullptr;
        // Reset and a Display color drop report what they changed, with Undo while that edit is the last one.
        if (last && last.get() != before && (command == "item.reset" || command == "item.color"))
            candidate.notify("result", Notice{"result", ui::ToastSeverity::success,
                                              result_message(candidate, command, arguments), last});
        std::erase_if(candidate.notices, [&](const Notice& notice) { return notice.entry && notice.entry != last; });
        if (command == "item.rename" || command == "item.enabled") candidate.menu = OpenMenu::none;
        // A command run from a menu bar menu closes it; focus then returns to where it was.
        if (candidate.menu == OpenMenu::bar && !command.starts_with("menubar.") && !command.starts_with("submenu.")) {
            candidate.menu = OpenMenu::none;
            candidate.bar_menu.clear();
            candidate.bar_submenu.clear();
        }
        // Every command other than its own query runs from the palette's rows, and closes it.
        const bool from_palette =
            state.palette && command != "palette.search" && command != "palette.active" && command != "palette.close";
        if (from_palette) {
            candidate.palette = false;
            candidate.palette_active.reset();
            clear_text(candidate.palette_query);
        }
        // Rename opens the General editor, while grid activation edits the selected row in place.
        if (command == "item.rename") candidate.section = "general";
        if (candidate.section != "items" ||
            (candidate.selected != state.selected && !command.starts_with("table.edit.")))
            candidate.editing_table_name = false;
        focus_after(command, candidate, change);
        const bool keeps_feedback = candidate.notice("feedback") != nullptr;
        std::optional<Browse> browsing;
        // The chooser starts from the shown item's path; open_file_dialog() opens it.
        if (command == "item.texture.browse")
            browsing =
                Browse{candidate.selected, ui::file_dialog_request(candidate.item().texture, reflected("texture").file),
                       change.source()};
        change.set(shown, std::make_shared<const State>(std::move(candidate)));
        change.on_accept([this, keeps_feedback, browsing = std::move(browsing)] {
            ++executions;
            if (!keeps_feedback) feedback.clear();
            if (browsing) browse = browsing;
        });
    }
    // Where focus goes after a command. A chosen Purpose returns focus to its trigger as the list closes. Once the
    // command's presentation is accepted and the popups it closed have returned focus, the name editor takes it after
    // Rename, the edited cell after Done, the partner of a history button that runs out of entries, and the shown
    // item's row when the pressed control leaves with its notice, check status or breadcrumb step. Closing a panel from
    // its tab or close button focuses the tab of a panel still shown.
    void focus_after(const std::string& command, const State& candidate, ui::Change& change) {
        if (command.starts_with("purpose.") && command != "purpose.toggle" && state.menu == OpenMenu::purpose)
            return change.focus("purpose");
        const auto pressed = runtime.focused();
        const auto row = "hierarchy-item-" + candidate.selected;
        std::optional<std::string> target;
        if (command == "item.rename" || command.starts_with("table.edit."))
            target = "name";
        else if (command == "table.done")
            target = ui::table_cell_id("items", candidate.selected, "name");
        else if (command == "edit.undo" && pressed == "tool-undo" && !candidate.history.can_undo())
            target = "tool-redo";
        else if (command == "edit.redo" && pressed == "tool-redo" && !candidate.history.can_redo())
            target = "tool-undo";
        else if (command == "check.cancel" && pressed == "check-cancel")
            target = "check-close";
        else if (command == "check.close" && pressed == "check-close")
            target = row;
        else if (pressed && pressed->starts_with("notices-")) {
            // A notice's buttons leave with it.
            const auto key = pressed->substr(8, pressed->find('-', 8) - 8);
            if (!candidate.notice(key)) target = row;
        } else if (pressed && pressed->starts_with("path-") && command.starts_with("select."))
            target = row; // A breadcrumb step becomes the current location, which takes no focus.
        else if (pressed && pressed->starts_with("dock-stack-") && command.starts_with("dock.close.")) {
            // Focus stays in the group while it shows another panel, and else goes to the next group or the View menu,
            // which opens the panels again.
            const auto stacks = dock_stacks(candidate.dock);
            const auto group = dock_panel_stack(candidate.dock, command.substr(11));
            auto next = std::find_if(stacks.begin(), stacks.end(),
                                     [&](const DockNode* stack) { return stack->key == group && stack->displayed(); });
            if (next == stacks.end())
                next = std::find_if(stacks.begin(), stacks.end(),
                                    [](const DockNode* stack) { return stack->displayed(); });
            target = next == stacks.end() ? "menubar-view"
                                          : std::string(dock_id) + "-stack-" + (*next)->key + "-tab-" + (*next)->active;
        }
        if (target) change.on_accept([this, target] { then = target; });
    }

public:
    // Presents a stored panel layout, when the file holds one. A file that cannot be used is reported and leaves the
    // layout as it is.
    void restore_layout(LayoutFile& file) {
        auto stored = file.load();
        if (stored && *stored.value) {
            state.dock = std::move(**stored.value);
            refresh();
            settle();
        }
        if (!stored)
            report("Restoring the panel layout", "the window", stored.diagnostics);
        else // Panels left out are no failure.
            for (const auto& diagnostic : stored.diagnostics)
                std::cerr << "Panel layout: " << diagnostic.code << " at " << diagnostic.path << ": "
                          << diagnostic.message << '\n';
    }
    // Opens the requested chooser, after dispatch returned and outside core traversal, and applies its answer.
    void open_file_dialog() {
        if (!browse) return;
        const auto pending = std::move(*browse);
        browse.reset();
        if (!file_dialog)
            return report(
                "Choose texture", pending.item,
                {{"file_dialog_unavailable", Severity::error, "/file_dialog", "No file chooser is connected."}});
        complete_file_dialog(pending, file_dialog(pending.request));
    }
    // Applies a chooser's answer. A cancelled chooser changes nothing. A chosen path replaces the texture only
    // while it is still the path the chooser started from; it runs item.texture.choose, so it is one ordinary
    // edit with its own history entry.
    void complete_file_dialog(const Browse& pending, Result<std::optional<std::string>> answer) {
        if (!answer) return report("Choose texture", pending.item, answer.diagnostics);
        if (!*answer.value) return;
        const auto item = std::find_if(state.items.begin(), state.items.end(),
                                       [&](const Item& item) { return item.id == pending.item; });
        auto chosen = item == state.items.end()
                          ? Result<TextEditState>{std::nullopt,
                                                  {{"file_dialog_stale", Severity::error, "/path",
                                                    "The item was removed while the chooser was open."}}}
                          : ui::apply_file_dialog_choice(item->texture, pending.request, **answer.value);
        if (!chosen) return report("Choose texture", pending.item, chosen.diagnostics);
        const CommandArguments arguments{{"item", CommandObjectId{pending.item}}, {"path", chosen.value->text}};
        const auto outcome =
            outcome_of(call([&] { return runtime.invoke("item.texture.choose", arguments, pending.source); }));
        report("Choose texture", pending.item, outcome.diagnostics);
    }
    // What the host finds at the shown item's texture path, before every presentation: a lexical type check,
    // then whether the file exists.
    void present_texture(State& candidate) const {
        const auto& path = candidate.item().texture.text;
        candidate.texture_status = path.empty() ? std::string()
                                   : !ui::file_type_accepts(reflected("texture").file.filters, path)
                                       ? "Not an image file."
                                   : file_exists && !file_exists(path) ? "File not found."
                                                                       : std::string();
    }
    // Whether the current feedback is on screen as the error notice.
    bool feedback_shown() const {
        const auto message = view.tree->find("notices-feedback-message");
        if (feedback.empty() || !message) return false;
        const auto& properties = view.tree->get(*message)->properties;
        const auto text = properties.find("text");
        return text != properties.end() && text->second == Property{feedback};
    }
    // Whether the caret is in the hidden part of its blink at `now`. It starts again, shown, from the first frame
    // that presents it in another field or after an edit or a move.
    bool caret_hidden(double now) {
        std::optional<CaretKey> key;
        if (const auto field = focused_text(view.focused); field && !view.editing.empty()) {
            const auto& text = text_field(state, *field);
            key = {*field, text.owner, text.revision};
        }
        if (key != caret_shown) caret_blink.restart(now);
        caret_shown = key;
        return key && !caret_blink.visible(now);
    }
    // When the caret next appears or disappears by itself, as of the frame presented at `now`.
    std::optional<double> caret_changes_at(double now) const {
        return caret_shown ? caret_blink.changes_at(now) : std::nullopt;
    }
    // The paint list to present at host time `now`, in nondecreasing seconds: the accepted view's own paint
    // unless a transition is running or the caret is hidden. Each call takes the current view's styles as the targets, so a change
    // starts easing from the frame that first presents it.
    const UiDrawList& present(double now) {
        require(transitions.update(*view.tree, view.styles, now).empty(), "Accepted styles must be presentable");
        require(moves.update(*view.tree, view.styles, *view.layout, now).empty(),
                "Accepted layouts must be presentable");
        view.motion.reset();
        const bool moving = moves.running(now);
        const bool geometry = transitions.geometry_running(now) || moving;
        const bool styling = transitions.running(now) || moving;
        const bool hidden = caret_hidden(now);
        if (!styling && presence_initialized && !notices_presented && state.notices.empty()) {
            if (!hidden) return view.paint;
            auto editing = view.editing;
            for (auto& field : editing) field.caret.reset();
            presented = take(runtime.frame_with(editing));
            return presented;
        }
        auto shown_styles =
            styling ? transitions.present(now) : std::vector<ResolvedStyle>(view.styles.begin(), view.styles.end());
        if (moving) shown_styles = moves.present(shown_styles, now);
        const auto paint_frame = [&](const LayoutResult& layout, std::vector<TextEditingPaint> editing) {
            if (hidden)
                for (auto& field : editing) field.caret.reset();
            auto paint = build_paint_list({view.tree, shown_styles, &layout, &text, now, editing}, presence);
            if (paint) {
                presence_initialized = true;
                notices_presented = !state.notices.empty() || presence.running(now);
            }
            return paint;
        };
        if (geometry) {
            std::vector<Point> requested(view.tree->size());
            for (const auto& box : view.layout->boxes)
                if (box.scroll) requested[box.node.index] = box.scroll->offset;
            auto layout = compute_layout({view.tree, shown_styles, viewport, &text, requested});
            if (!layout) return view.paint;
            auto editing = editing_paint(view, *layout.value, shown_styles, state, view.focused, text);
            auto inspection = capture_inspection({view.tree, shown_styles, &*layout.value, nullptr, view.focused});
            if (!inspection) return view.paint;
            auto paint = paint_frame(*layout.value, editing);
            if (!paint) return view.paint;
            view.motion =
                View::MotionFrame{std::move(shown_styles), std::move(*layout.value), std::move(*inspection.value)};
            presented = std::move(*paint.value);
            return presented;
        }
        auto paint = paint_frame(*view.layout, view.editing);
        if (!paint || (!styling && !hidden && !presence.running(now))) return view.paint;
        presented = std::move(*paint.value);
        return presented;
    }
    // Whether a frame at `now` would differ from the accepted view's paint; the host schedules frames until not.
    bool animating(double now) const { return transitions.running(now) || moves.running(now) || presence.running(now); }
    // Whether host-run work is due on later frames, so the host keeps advancing it.
    bool working() const { return state.check && state.check->running(); }
    // Whether a shown notice will expire, so the host keeps advancing until it does.
    bool waiting() const {
        return std::any_of(state.notices.begin(), state.notices.end(),
                           [](const Notice& notice) { return ui::toast_duration(notice.severity).has_value(); });
    }
    // Removes the notices whose time is up at host time `now`. A notice's time starts with the first advance
    // that shows it and starts again while focus is on one of its buttons, so it never leaves under the
    // keyboard. Returns whether any expired.
    bool expire(double now) {
        const auto focused = focused_id();
        return std::erase_if(state.notices, [&](Notice& notice) {
                   const auto duration = ui::toast_duration(notice.severity);
                   if (!duration) return false;
                   if (!notice.shown || (focused && focused->starts_with("notices-" + notice.key + "-")))
                       notice.shown = now;
                   return now - *notice.shown >= *duration;
               }) > 0;
    }
    // Whether a selection dragged beyond a long text scrolls it, so the host keeps advancing.
    bool scrolls_selection() const { return runtime.scrolls_selection(); }
    // Does the item check's work due by host time `now`, in nondecreasing seconds, and publishes its progress
    // as an ordinary view replacement. The first call after Check items starts its clock. Returns whether the
    // view changed. Items reordered meanwhile are still checked once each, in the order the check started with.
    bool advance(double now) {
        // A selection dragged beyond a long text goes on; nothing else of the runtime follows its clock here.
        const bool scrolled = runtime.scrolls_selection() && take(call([&] { return runtime.advance(now); })).replaced;
        const bool expired = expire(now);
        if (!working()) {
            if (expired) refresh();
            return expired || scrolled;
        }
        auto next = *state.check;
        if (!next.started) next.started = now;
        const double elapsed = now - *next.started;
        next.collecting = elapsed < check_collect_seconds;
        if (next.collecting) next.spin = ui::spinner_step(elapsed);
        if (!next.collecting) {
            const auto steps = std::floor((elapsed - check_collect_seconds) / check_step_seconds + 1e-9);
            const auto due = std::min(next.order.size(), static_cast<std::size_t>(steps));
            for (; next.checked < due; ++next.checked) {
                const auto item = std::find_if(state.items.begin(), state.items.end(),
                                               [&](const Item& item) { return item.id == next.order[next.checked]; });
                if (item == state.items.end()) continue;
                for (auto& message : check_item(*item)) next.issues.push_back({item->id, std::move(message)});
            }
        }
        const bool changed = expired || next.collecting != state.check->collecting ||
                             next.checked != state.check->checked || next.spin != state.check->spin;
        const bool cancel_focused = focused_id() == "check-cancel";
        state.check = std::move(next);
        if (!changed) return scrolled;
        refresh();
        // Finishing removes Cancel; focus moves to Close in its place.
        if (cancel_focused && !working()) focus_id("check-close");
        return true;
    }
    // Whether the Performance panel is shown with a live display, so the host refreshes it.
    bool observing() const {
        return panel_shown(state.dock, "performance") &&
               performance.read([](const std::shared_ptr<const PerformanceShown>& shown) { return !shown->paused; });
    }
    // The fonts of the accepted view, the panel's own text included. Runs outside the recorded frames, so its shaping is
    // in none of their figures.
    FontsShown observe_fonts() {
        return fonts_shown(*view.tree, take(observe_text_fonts({view.tree, view.styles, view.layout, &text})),
                           face_names);
    }
    // Shows the profiler's newest frames once the live panel's snapshot is performance_refresh seconds old at host
    // time `now`, in nondecreasing seconds; the first call refreshes at once. Returns whether the view changed.
    bool refresh_performance(double now) {
        if (!observing() || (performance_at && now - *performance_at < performance_refresh)) return false;
        performance_at = now;
        auto next = *performance.read();
        next.snapshot = profiler->snapshot(performance_frames);
        next.fonts = observe_fonts();
        next.capturing = profiler->enabled();
        if (const auto& now_shown = *performance.read(); next.snapshot == now_shown.snapshot &&
                                                         next.fonts == now_shown.fonts &&
                                                         next.capturing == now_shown.capturing)
            return false;
        (void)take(call([&] {
            return runtime.update([&](ui::Change& change) {
                change.set(performance, std::make_shared<const PerformanceShown>(std::move(next)));
            });
        }));
        return true;
    }
    // Replaces the Inspector's own profiler outside any update, such as to start capture, optionally reading
    // `clock`; the panel then shows the new, empty history.
    void profile(ProfilingOptions options, std::unique_ptr<ProfileClock> clock = nullptr) {
        require(profiler == &owned_profiler, "Only the Inspector's own profiler can be replaced");
        if (clock) options.clock = clock.get();
        owned_profiler = take(FrameProfiler::create(options));
        profile_clock = std::move(clock);
        performance_at.reset();
        const auto paused = performance.read()->paused;
        (void)take(call([&] {
            return runtime.update([&](ui::Change& change) {
                change.set(performance, std::make_shared<const PerformanceShown>(
                                            PerformanceShown{.capturing = owned_profiler.enabled(), .paused = paused}));
            });
        }));
    }
    // Resolves every later view with the platform's motion preference.
    void prefer(Motion motion) {
        if (runtime.motion() == motion) return;
        (void)take(call([&] { return runtime.update([&](ui::Change& change) { change.motion(motion); }); }));
    }
    // Focuses the shown item's Hierarchy row, or nothing when the search hides it.
    void focus_row() {
        if (view.tree->find("hierarchy-item-" + state.selected))
            focus_id("hierarchy-item-" + state.selected);
        else
            refresh(true);
    }
    // Runs the command a host dispatcher requested, from the control it names.
    CommandOutcome operate(const ActionRequest& action, CommandSource source) {
        return outcome_of(call([&] { return runtime.invoke(action.action, {}, source); }));
    }
    // Requests the typed item.move command, as a drop or Alt+Up/Down does.
    CommandOutcome move(std::string_view item, const CollectionDropTarget& target,
                        CommandSource source = CommandSource::pointer) {
        const CommandArguments arguments{
            {"item", CommandObjectId{std::string(item)}},
            {"target", CommandObjectId{target.key}},
            {"placement", std::string(target.placement == DropPlacement::after ? "after" : "before")}};
        return outcome_of(call([&] { return runtime.invoke("item.move", arguments, source); }));
    }
    // Requests the typed dock.move command, as a panel tab drop does.
    CommandOutcome dock(std::string_view panel, std::string_view target, DockPlacement placement,
                        CommandSource source = CommandSource::pointer) {
        const CommandArguments arguments{{"panel", std::string(panel)},
                                         {"target", std::string(target)},
                                         {"placement", dock_placement_name(placement)}};
        return outcome_of(call([&] { return runtime.invoke("dock.move", arguments, source); }));
    }
    // Requests the typed item.color command, as a Display color drop does.
    CommandOutcome copy_color(std::string_view item, std::string_view from,
                              CommandSource source = CommandSource::pointer) {
        const CommandArguments arguments{{"item", CommandObjectId{std::string(item)}},
                                         {"from", CommandObjectId{std::string(from)}}};
        return outcome_of(call([&] { return runtime.invoke("item.color", arguments, source); }));
    }
    // Requests the typed item.texture.choose command, as an agent or the chooser's answer does.
    CommandOutcome choose_texture(std::string_view item, std::string path,
                                  CommandSource source = CommandSource::agent) {
        const CommandArguments arguments{{"item", CommandObjectId{std::string(item)}}, {"path", std::move(path)}};
        return outcome_of(call([&] { return runtime.invoke("item.texture.choose", arguments, source); }));
    }
    // Ctrl+Z undoes; Ctrl+Y and Ctrl+Shift+Z redo, repeating while held. Returns true when consumed.
    bool history_key(const KeyDown& key, CommandSource source) {
        const bool undo = key.key == Key::z && key.modifiers == Modifiers{.control = true};
        const bool redo = (key.key == Key::y && key.modifiers == Modifiers{.control = true}) ||
                          (key.key == Key::z && key.modifiers == Modifiers{.shift = true, .control = true});
        // Behind the open palette, history runs only from its rows.
        if ((!undo && !redo) || state.palette) return false;
        // An unfinished pointer gesture keeps its edit open; history waits for its release.
        if (!pressed_pointers.empty() || !(undo ? state.history.can_undo() : state.history.can_redo())) return true;
        const auto outcome =
            outcome_of(call([&] { return runtime.invoke(undo ? "edit.undo" : "edit.redo", {}, source); }));
        report(undo ? "Undo" : "Redo", state.selected, outcome.diagnostics);
        return true;
    }
    // Runs the node-free Clear search command; false when the query is already empty.
    bool clear_search(CommandSource source) {
        if (state.search.text.empty()) return false;
        ++gesture_serial;
        checked(outcome_of(call([&] { return runtime.invoke("hierarchy.clear_search", {}, source); })));
        return true;
    }
    // Opens the command palette through the node-free palette.open command, as Ctrl+Shift+P and F1 do.
    // False while it is already open or a popup is.
    bool open_palette(CommandSource source) {
        if (state.palette || state.menu != OpenMenu::none) return false;
        // The runtime remembers the opener, so closing returns focus to it.
        ++gesture_serial;
        checked(outcome_of(call([&] { return runtime.invoke("palette.open", {}, source); })));
        return true;
    }
    // The agent entry closes the palette without running a command, as Escape and Cancel do; focus returns to the
    // opener.
    void close_palette() {
        checked(outcome_of(call([&] { return runtime.invoke("palette.close", {}, CommandSource::agent); })));
    }
    // Runs the palette row for `command` through its own activate action, as Enter on the active row and a
    // click on the row do; an agent uses the same path. A missing or disabled row runs nothing and says why.
    CommandOutcome run_palette(std::string_view command, CommandSource source) {
        const auto error = [](std::string code, std::string message) {
            return CommandOutcome{
                CommandOutcomeStatus::error, {}, {{std::move(code), Severity::error, "/palette", std::move(message)}}};
        };
        const auto shown_palette = palette_view(state, palette_commands_of(state));
        const auto* entry = state.palette ? shown_palette.entry(command) : nullptr;
        const auto row = "palette-list-item-" + std::string(command);
        if (!entry || !view.tree->find(row))
            return error("palette_command", "The command palette does not list '" + std::string(command) + "'.");
        if (!runnable(*entry))
            return error("command_disabled", entry->needs_arguments ? "This command needs arguments."
                                             : entry->command.state.disabled_reason.empty()
                                                 ? "This command is not available now."
                                                 : entry->command.state.disabled_reason);
        ++gesture_serial;
        return outcome_of(call([&] { return runtime.activate(row, source); }));
    }
    // An agent's request for one palette command: open the palette, then run the command's row as a
    // person would. A rejected request leaves the palette closed and the items unchanged.
    CommandOutcome invoke(std::string_view command, CommandSource source = CommandSource::agent) {
        if (!state.palette && !open_palette(source))
            return {CommandOutcomeStatus::error,
                    {},
                    {{"palette_unavailable", Severity::error, "/palette", "Close the open popup first."}}};
        auto outcome = run_palette(command, source);
        if (state.palette) close_palette();
        return outcome;
    }
    // Ctrl+Shift+P and F1 open the palette; while it is open they do nothing, as other shortcuts do. The runtime
    // routes the open palette's keys. Returns true when consumed.
    bool palette_input(const InputEvent& event, CommandSource source) {
        const auto* key = std::get_if<KeyDown>(&event.data);
        const bool opener =
            key && ((key->key == Key::p && key->modifiers == Modifiers{.shift = true, .control = true}) ||
                    (key->key == Key::f1 && key->modifiers == Modifiers{}));
        if (!opener) return false;
        if (!state.palette && !key->repeat && pressed_pointers.empty()) open_palette(source);
        return true;
    }
    // Control+F focuses the Hierarchy search box with its query selected, so typing replaces it. In the
    // focused search box, Escape clears a query and Down moves focus to the first matching row, or the
    // first row without a query. Returns true when consumed.
    bool search_key(const KeyDown& key, std::optional<NodeHandle> focused, CommandSource source) {
        const auto box = view.tree->find("search");
        if (key.key == Key::f && key.modifiers == Modifiers{.control = true}) {
            if (key.repeat || state.menu != OpenMenu::none || state.palette || !box) return true;
            focus_id("search");
            const auto& query = state.search;
            if (query.anchor != 0 || query.caret != query.text.size())
                checked(try_text(TextField::search,
                                 {query.owner, query.revision, TextEditSelection{0, query.text.size()}}, source));
            return true;
        }
        if (!focused || focused != box || key.modifiers != Modifiers{}) return false;
        if (key.key == Key::escape) return !key.repeat && clear_search(source);
        if (key.key != Key::down) return false;
        const auto keys = ui::virtual_keys(hierarchy_items(state));
        if (keys.empty()) return true;
        auto target = keys.front();
        for (const auto& row : keys)
            if (const auto* item = find_item(row); item && ui::search_matches(state.search.text, item->name.text)) {
                target = row;
                break;
            }
        focus_id("hierarchy-item-" + target);
        return true;
    }
    const Item* find_item(std::string_view id) const {
        const auto found =
            std::find_if(state.items.begin(), state.items.end(), [&](const Item& item) { return item.id == id; });
        return found == state.items.end() ? nullptr : &*found;
    }
    std::optional<std::string> focused_id() const { return runtime.focused(); }
    // One discrete activation, like a press or key: it starts its own history gesture.
    void action(std::string_view id, CommandSource source = CommandSource::keyboard) {
        ++gesture_serial;
        checked(outcome_of(call([&] { return runtime.activate(id, source); })));
    }
    // Presents the accepted state again, after host work changed it; `reveal` scrolls focus into view.
    void refresh(bool reveal = false) {
        const auto focused = runtime.focused();
        auto result = call([&] {
            return runtime.update([&](ui::Change& change) {
                change.set(shown, std::make_shared<const State>(state));
                if (reveal && focused) change.focus(*focused);
            });
        });
        // The focused control can leave with the change, such as a closed popup's option; focus then recovers.
        if (!result && reveal && focused)
            result = call([&] {
                return runtime.update(
                    [&](ui::Change& change) { change.set(shown, std::make_shared<const State>(state)); });
            });
        (void)take(std::move(result));
    }
    void resize(Size size) {
        const auto previous = viewport;
        viewport = size;
        auto result = call([&] { return runtime.resize(size); });
        if (!result) viewport = previous;
        (void)take(std::move(result));
    }
    void input(InputEvent event, CommandSource source = CommandSource::keyboard) {
        // Each press or discrete event starts a gesture; moves, releases and keys while a pointer
        // is pressed (such as Escape during a scrub) continue it, so its edits merge into one entry.
        const bool down = std::holds_alternative<PointerDown>(event.data);
        if (down || pressed_pointers.empty()) ++gesture_serial;
        if (down) pressed_pointers.insert(std::get<PointerDown>(event.data).pointer.value);
        std::optional<std::uint32_t> released;
        if (const auto* up = std::get_if<PointerUp>(&event.data)) released = up->pointer.value;
        if (const auto* cancel = std::get_if<PointerCancel>(&event.data)) released = cancel->pointer.value;
        const auto focused = focused_id();
        time = std::max(time, event.timestamp);
        route(std::move(event), source);
        if (released) pressed_pointers.erase(*released);
        // Typing joins one entry until focus moves to another control.
        if (focused_id() != focused) state.history.open.reset();
    }
    // Input goes to the Inspector's own dispatchers for what the runtime does not route yet, then to the runtime.
    void route(InputEvent event, CommandSource source = CommandSource::keyboard) {
        const auto diagnostics = validate(event);
        require(diagnostics.empty(), "Invalid normalized Inspector input");
        // Input that can move focus, selection or menus first closes the preedit; it never commits.
        if (!std::holds_alternative<PointerMove>(event.data) && !std::holds_alternative<PointerUp>(event.data) &&
            !std::holds_alternative<PointerCancel>(event.data) && !std::holds_alternative<Scroll>(event.data) &&
            runtime.composing())
            (void)call([&] { return runtime.ime({ImeStep::Kind::cancel}, source); });
        // The palette's shortcuts come first. The runtime routes the open palette, a Modal whose background controls
        // are ineligible for the ordinary routing below.
        if (palette_input(event, source)) return;
        // The runtime's open Purpose list takes a press anywhere before the host's controls; its keys follow the
        // ordinary routing below.
        if (state.menu == OpenMenu::purpose && !key_input(event)) return forward(event, source);
        // The runtime routes the Display color drag and scrubs numeric fields. While either holds the pointer, Escape
        // and Cancel go to it first, cancelling the drag or restoring the value the scrub started at, and other keys
        // end it, a scrub with its last value, before they are routed.
        if ((scrubbing() || dragging_color()) && !std::holds_alternative<PointerMove>(event.data) &&
            !std::holds_alternative<PointerDown>(event.data) && !std::holds_alternative<PointerUp>(event.data) &&
            !std::holds_alternative<PointerCancel>(event.data) && !std::holds_alternative<Scroll>(event.data) &&
            !std::holds_alternative<KeyUp>(event.data)) {
            const auto* key = std::get_if<KeyDown>(&event.data);
            if (std::holds_alternative<Cancel>(event.data) ||
                (key && key->key == Key::escape && key->modifiers == Modifiers{})) {
                if (point(event, source)) return;
            } else {
                cancel_pointers();
            }
        }
        if (const auto* down = std::get_if<PointerDown>(&event.data); down && down->button == PointerButton::primary) {
            const auto target = take(hit_test(view.hit(), down->position)).target;
            const auto within = [&](const char* id) {
                const auto node = view.tree->find(id);
                return target && node && view.contains(*node, *target);
            };
            if (within("search-clear")) {
                // The clear part focuses the search box and empties the query on press.
                focus_id("search");
                if (!clear_search(source)) refresh(true);
                return;
            }
            if (state.palette && within("palette-search-clear")) {
                // The palette query is view state: its clear part empties it without a command.
                focus_id("palette-search");
                clear_text(state.palette_query);
                state.palette_active.reset();
                refresh(true);
                return;
            }
        }
        if (std::holds_alternative<PointerMove>(event.data) || std::holds_alternative<PointerDown>(event.data) ||
            std::holds_alternative<PointerUp>(event.data) || std::holds_alternative<PointerCancel>(event.data) ||
            std::holds_alternative<Scroll>(event.data))
            return (void)point(event, source);
        const auto focused = view.focused;
        const auto origin = focused_id();
        const auto* key = std::get_if<KeyDown>(&event.data);
        bool forwarded = false; // Whether the runtime already saw the key and took nothing.
        if (key && search_key(*key, focused, source)) return;
        if (key && history_key(*key, source)) return;
        // Text fields take no Tab: it moves focus as logical input below, which also closes an open Material list.
        const bool tab = key && key->key == Key::tab;
        if (const auto field = tab ? std::nullopt : focused_text(focused)) {
            if (*field == TextField::name && state.editing_table_name && key && key->key == Key::enter &&
                key->modifiers == Modifiers{}) {
                if (!key->repeat) checked(outcome_of(call([&] { return runtime.invoke("table.done", {}, source); })));
                return;
            }
            const auto selected = state.selected;
            // The runtime edits the focused field and copies, cuts and pastes through the clipboard services.
            const bool clip = key && (key->key == Key::c || key->key == Key::x || key->key == Key::v) &&
                              key->modifiers == Modifiers{.control = true} && !key->repeat;
            typing = !clip;
            const auto result = call([&] { return runtime.dispatch(event, source); });
            typing = false;
            if (clip) {
                clipboard_diagnostics = problems(result);
                report(key->key == Key::c   ? "Copy"
                       : key->key == Key::x ? "Cut"
                                            : "Paste",
                       selected, clipboard_diagnostics);
                return;
            }
            if (!result || !result.value->executions.empty()) {
                edit_diagnostics = problems(result);
                report(std::string(info(*field).subject) + " edit", selected, edit_diagnostics);
                return;
            }
            // Logical focus input moves focus without being consumed; routing it again would skip a control.
            if (result.value->consumed || focused_id() != origin) return;
            forwarded = true;
        }
        if (const auto field = focused_number(focused)) {
            const auto selected = state.selected;
            const auto result = call([&] { return runtime.dispatch(event, source); });
            if (!result || !result.value->executions.empty()) {
                edit_diagnostics = problems(result);
                report(number_fields[*field].name, selected, edit_diagnostics, number_fields[*field].range);
                return;
            }
            if (result.value->consumed || focused_id() != origin) return;
            forwarded = true;
        }
        if (focused && focused == view.tree->find("amount")) {
            // The runtime steps the focused Slider by key; a gamepad steps it here.
            if (const auto* navigation = std::get_if<Navigate>(&event.data)) {
                const bool lower = navigation->direction == Direction::left || navigation->direction == Direction::down;
                set_amount(std::clamp(state.item().amount + (lower ? -5 : 5), 0, 100), source);
                return;
            }
            if (key && key->modifiers == Modifiers{} &&
                (key->key == Key::left || key->key == Key::right || key->key == Key::up || key->key == Key::down ||
                 key->key == Key::home || key->key == Key::end))
                return forward(event, source);
        }
        if (key && hierarchy_key(*key, event.timestamp, focused, source)) return;
        if (key && key->modifiers == Modifiers{.alt = true} && (key->key == Key::up || key->key == Key::down)) {
            if (const auto moved = focused_item(focused)) {
                // Alt+Up/Down move the focused Scene child one place; the ends stay put. A filtered
                // Hierarchy hides neighbors, so reordering waits for Clear search.
                if (searching(state)) return;
                const auto& items = state.items;
                const auto at =
                    std::find_if(items.begin() + 1, items.end(), [&](const Item& item) { return item.id == *moved; });
                const bool up = key->key == Key::up;
                if (up ? at - items.begin() > 1 : at + 1 != items.end())
                    checked(move(*moved,
                                 {(up ? at - 1 : at + 1)->id, up ? DropPlacement::before : DropPlacement::after},
                                 source));
                return;
            }
        }
        // Tab moves focus as logical input, which also closes an open list.
        if (key && key->key == Key::tab)
            event.data =
                key->modifiers.shift ? decltype(event.data){FocusPrevious{}} : decltype(event.data){FocusNext{}};
        // The runtime's controls take their keys first, such as a ComboBox's Alt+Down, a split handle's arrows and
        // Home/End in a collection; arrows none takes move focus as logical input.
        if (!forwarded && key_input(event)) {
            const auto result = take(call([&] { return runtime.dispatch(event, source); }));
            for (const auto& execution : result.executions) checked(execution.outcome);
            if (result.consumed || !result.executions.empty()) return;
        }
        if (std::holds_alternative<kumihimo::TextInput>(event.data)) return;
        if (const auto* plain = std::get_if<KeyDown>(&event.data); plain && plain->modifiers == Modifiers{}) {
            switch (plain->key) {
                case Key::left:
                    event.data = Navigate{Direction::left};
                    break;
                case Key::right:
                    event.data = Navigate{Direction::right};
                    break;
                case Key::up:
                    event.data = Navigate{Direction::up};
                    break;
                case Key::down:
                    event.data = Navigate{Direction::down};
                    break;
                default:
                    break;
            }
        }
        if (std::holds_alternative<KeyDown>(event.data)) return;
        forward(event, source);
    }
    static bool key_input(const InputEvent& event) {
        return std::holds_alternative<KeyDown>(event.data) || std::holds_alternative<kumihimo::TextInput>(event.data);
    }
    // False when the control is absent, for example on the other Inspector tab.
    bool focused_on(std::string_view id) const { return runtime.focused() == id; }
    void focus_id(std::string_view id) {
        (void)take(call([&] { return runtime.update([&](ui::Change& change) { change.focus(std::string(id)); }); }));
    }
    const SemanticNode& observed(std::string id) const {
        const auto& inspection = view.presented_inspection();
        const auto target = take(resolve_target(inspection, AuthorIdTarget{std::move(id)}));
        const auto semantic = inspection.elements[target.index].semantic;
        require(semantic.has_value(), "Inspector observation has no semantic entry");
        return inspection.semantics.nodes[*semantic];
    }
    std::string observed_name(std::string id) const { return observed(std::move(id)).name; }
    // Whether the displayed node `id` is presentation only, without a semantic entry.
    bool unobserved(std::string id) const {
        const auto& inspection = view.presented_inspection();
        const auto target = take(resolve_target(inspection, AuthorIdTarget{std::move(id)}));
        return !inspection.elements[target.index].semantic.has_value();
    }
    // The text of the Text node `id`.
    std::string text_of(std::string_view id) const {
        const auto& properties = view.tree->get(*view.tree->find(id))->properties;
        return std::get<std::string>(properties.find(property_names::text)->second);
    }
    std::optional<bool> observed_checked(std::string id) const { return observed(std::move(id)).selected; }
    std::string observed_value(std::string id) const { return observed(std::move(id)).value.value_or(""); }
    // The accepted view with the caret, shown, and the selection or preedit it paints.
    ReplayReload recorded_view() const {
        ReplayReload recorded{view.tree->document(), {view.styles.begin(), view.styles.end()}};
        if (const auto field = focused_text(view.focused); field && !view.editing.empty()) {
            auto shown = take(display_text_edit(text_field(state, *field)));
            const auto offset = [](std::size_t value) { return static_cast<std::uint32_t>(value); };
            const auto& paint = view.editing.front();
            recorded.text_editing =
                ReplayTextEditing{.node = std::string(info(*field).id) + "-value",
                                  .caret = offset(shown.caret),
                                  .begin = offset(shown.composing ? shown.preedit_begin : shown.anchor),
                                  .end = offset(shown.composing ? shown.preedit_end : shown.caret),
                                  .composing = shown.composing,
                                  .clauses = std::move(shown.clauses),
                                  .caret_color = paint.caret_color,
                                  .range_color = paint.selection_color};
        }
        return recorded;
    }
    CommandOutcome try_edit(TextEditRequest request, CommandSource source = CommandSource::keyboard) {
        return try_text(TextField::name, std::move(request), source);
    }
    // Executes one logical edit through the text field's own command.
    CommandOutcome try_text(TextField field, TextEditRequest request, CommandSource source = CommandSource::keyboard) {
        edit = std::move(request);
        const auto outcome = outcome_of(call([&] { return runtime.invoke(info(field).command, {}, source); }));
        edit.reset();
        return outcome;
    }
    // The text field whose editor holds focus, if any; absent on the Display tab.
    std::optional<TextField> focused_text(std::optional<NodeHandle> focused) const {
        if (!focused) return std::nullopt;
        for (const auto field : all_text_fields)
            if (focused == view.tree->find(info(field).id)) return field;
        return std::nullopt;
    }
    // Caret geometry of the presented text in an editor's <id>-value Text, with the Text's content origin.
    std::optional<std::pair<TextCaretLayout, Point>> caret_layout(TextField field, std::string_view shown_text) {
        const auto value = view.tree->find(std::string(info(field).id) + "-value");
        if (!value) return std::nullopt;
        const auto found = std::find_if(view.layout->boxes.begin(), view.layout->boxes.end(),
                                        [&](const LayoutBox& box) { return box.node == *value; });
        if (found == view.layout->boxes.end() || !found->visible) return std::nullopt;
        const auto content = found->content_box();
        auto carets = layout_text_carets(text, shown_text, view.styles[value->index].text, {content.size.width});
        if (!carets) return std::nullopt;
        return std::pair{std::move(*carets.value), content.origin};
    }
    // The numeric field whose editor holds focus, if any.
    std::optional<std::size_t> focused_number(std::optional<NodeHandle> focused) const {
        if (!focused) return std::nullopt;
        for (std::size_t i = 0; i < number_fields.size(); ++i)
            if (focused == view.tree->find(number_fields[i].id)) return i;
        return std::nullopt;
    }
    bool resizing() const {
        const auto captured = runtime.captured();
        return captured && captured->starts_with(split_id(""));
    }
    // Whether a split along `axis` is dragged or its enabled handle is under the point.
    bool split_cursor(Point point, DockAxis axis) const {
        const auto hit = take(hit_test(view.hit(), point)).target;
        for (const auto* split : dock_splits(state.dock)) {
            if (split->axis != axis) continue;
            if (runtime.captured() == split_id(split->key)) return true;
            const auto geometry = take(split_pane_geometry(view.hit(), split_id(split->key)));
            if (geometry && geometry->enabled && hit == geometry->handle) return true;
        }
        return false;
    }
    // Whether the runtime's scrub holds a numeric field, from its press.
    bool scrubbing() const {
        const auto captured = runtime.captured();
        return captured && std::any_of(number_fields.begin(), number_fields.end(),
                                       [&](const auto& field) { return field.id == *captured; });
    }
    // A horizontal resize cursor over left/right splitters and over scrubbable numeric fields.
    bool horizontal_cursor(Point point) const {
        if (scrubbing()) return true;
        return split_cursor(point, DockAxis::horizontal) || take(number_drag_target(view.hit(), point)).has_value();
    }
    // A vertical resize cursor over top/bottom splitters.
    bool vertical_cursor(Point point) const { return split_cursor(point, DockAxis::vertical); }
    bool docking() const { return runtime.captured() == dock_id; }
    // The panel tab drag the runtime presents.
    std::optional<ui::DockDrag> dragged_tab() const { return tab_drag.read(); }
    bool reordering() const { return runtime.captured() == "hierarchy"; }
    // The Hierarchy row drag the runtime presents.
    std::optional<ui::CollectionDrag> dragged_row() const { return row_drag.read(); }
    bool dragging_color() const { return runtime.captured() == "display-color"; }
    // The Hierarchy item under a Display color drag that a drop would recolor, and every item a drop could recolor.
    std::optional<std::string> color_target() const {
        const auto drag = color_drag.read();
        return drag ? color_drop(state, state.selected, drag->target) : std::nullopt;
    }
    std::vector<std::string> color_targets() const {
        std::vector<std::string> keys;
        if (const auto drag = color_drag.read())
            for (const auto& over : drag->targets)
                if (auto key = color_drop(state, state.selected, over)) keys.push_back(std::move(*key));
        return keys;
    }
    // The text I-beam over the text editors.
    bool text_cursor(Point point) const { return take(text_pointer_target(view.hit(), point)).has_value(); }
    // The focused Hierarchy row's item, Scene included.
    std::optional<std::string> focused_row(std::optional<NodeHandle> focused) const {
        if (!focused) return {};
        for (const auto& item : state.items)
            if (focused == view.tree->find("hierarchy-item-" + item.id)) return item.id;
        return {};
    }
    // Runs the row's own select.<key> command with a selection gesture.
    void select_row(std::string_view key, SelectionGesture gesture, CommandSource source) {
        ++gesture_serial;
        selection_request = gesture;
        const auto outcome =
            outcome_of(call([&] { return runtime.activate("hierarchy-item-" + std::string(key), source); }));
        selection_request.reset();
        checked(outcome);
    }
    // Selection keys on a focused Hierarchy row: Control+A selects every visible row, Control+Space
    // toggles the row, Shift+Space extends to it, and Shift+Up/Down/Home/End move focus as the plain
    // key does and extend the selection to the new row. Returns true when consumed.
    bool hierarchy_key(const KeyDown& key, std::chrono::microseconds timestamp, std::optional<NodeHandle> focused,
                       CommandSource source) {
        const auto row = focused_row(focused);
        if (!row) return false;
        const auto mods = key.modifiers;
        if (key.key == Key::a && mods == Modifiers{.control = true}) {
            ++gesture_serial;
            checked(outcome_of(call([&] { return runtime.invoke("hierarchy.select_all", {}, source); })));
            return true;
        }
        if (key.key == Key::space && (mods == Modifiers{.control = true} || mods == Modifiers{.shift = true})) {
            if (!key.repeat)
                select_row(*row, mods.control ? SelectionGesture::toggle : SelectionGesture::extend, source);
            return true;
        }
        if (mods != Modifiers{.shift = true}) return false;
        InputEvent moved{timestamp, KeyDown{key.key}};
        if (key.key == Key::up || key.key == Key::down)
            moved.data = Navigate{key.key == Key::up ? Direction::up : Direction::down, key.repeat};
        else if (key.key != Key::home && key.key != Key::end)
            return false;
        checked(outcome_of(call([&] { return runtime.dispatch(moved, source); })));
        const auto target = focused_row(view.focused);
        if (target && target != row)
            select_row(*target, SelectionGesture::extend, source);
        else
            refresh(true);
        return true;
    }
    // The focused Hierarchy row's item when it is a Scene child.
    std::optional<std::string> focused_item(std::optional<NodeHandle> focused) const {
        if (!focused) return {};
        for (std::size_t i = 1; i < state.items.size(); ++i)
            if (focused == view.tree->find("hierarchy-item-" + state.items[i].id)) return state.items[i].id;
        return {};
    }
    bool composing() const { return runtime.composing().has_value(); }
    // Platform sessions compose in the focused text editor that started them, through the runtime.
    void ime(ImeStep step, CommandSource source = CommandSource::keyboard) {
        const auto selected = state.selected;
        typing = true; // A committed composition joins the surrounding typing.
        const auto result = call([&] { return runtime.ime(std::move(step), source); });
        typing = false;
        edit_diagnostics = problems(result);
        report("Composition", selected, edit_diagnostics);
    }
    // Logical caret rectangle in the composing, else the focused, text editor's presented text,
    // for the platform's composition window; its candidate window goes beside the converted clause. Multiple-line notes place it on the caret's visual row.
    std::optional<Rect> caret_rect() const { return runtime.caret(); }
    std::optional<Rect> candidate_anchor() const { return runtime.candidate_anchor(); }

private:
    // The last eased paint present() built, while it differs from the accepted paint.
    UiDrawList presented;
    bool presence_initialized = false, notices_presented = false;
    // Host requests a command reads while it runs, set only around the runtime call that runs it.
    std::optional<TextEditRequest> edit;
    std::optional<int> amount;
    std::optional<SelectionGesture> selection_request; // How the next select.<key> combines with the selection.
    // History merging: the input gesture an edit belongs to, pressed pointers and typed text edits.
    std::uint64_t gesture_serial = 0;
    std::set<std::uint32_t> pressed_pointers;
    bool typing = false;
    // The latest input time, which host-made pointer cancellations take.
    std::chrono::microseconds time{0};
    bool settling = false;
    std::optional<std::string> then; // The control a command focuses once its presentation settles.

    // Runs one runtime call, then observes its presentation and lets the host dispatchers follow it.
    template<class Work> Result<ui::RuntimeUpdate> call(Work&& work) {
        auto result = work();
        sync();
        if (settling) return result;
        settle();
        // A command's focus applies once the popups it closed have returned focus; an absent control takes none.
        while (then) {
            const auto target = std::exchange(then, std::nullopt);
            if (view.tree->find(*target)) focus_id(*target);
        }
        return result;
    }
    // Borrows the runtime's accepted presentation in the view and paints the focused text editor over it.
    void sync() {
        const auto shown_view = runtime.presentation();
        view.commands = shown_view.commands;
        view.tree = &shown_view.tree;
        view.styles = shown_view.styles;
        view.layout = &shown_view.layout;
        view.inspection = runtime.inspection();
        view.focused = shown_view.focused;
        view.motion.reset();
        view.editing = editing_paint(view, *view.layout, view.styles, state, view.focused, text);
        if (view.editing.empty())
            view.paint = runtime.frame();
        else
            view.paint = take(runtime.frame_with(view.editing));
    }
    // The host dispatchers follow each accepted presentation: a Modal or menu that opened takes focus, one that
    // closed returns it, a popup whose trigger left closes, and drags present their targets again, until nothing
    // changes.
    void settle() {
        settling = true;
        struct Done {
            bool& flag;
            ~Done() { flag = false; }
        } done{settling};
        for (int round = 0; round < 8 && follow(); ++round) {
        }
    }
    // One round of settle(); returns whether it changed the presentation.
    bool follow() {
        // The layout clamps each split to its panes' limits; the state takes the size it presents.
        std::vector<std::pair<std::string, float>> resolved;
        for (const auto* split : dock_splits(state.dock))
            if (const auto size = runtime.split(split_id(split->key)); size && *size != split->size)
                resolved.emplace_back(split->key, *size);
        if (!resolved.empty()) {
            for (const auto& [key, size] : resolved) state.dock = take(resize_split(state.dock, key, size));
            refresh();
            return true;
        }
        return false;
    }
    // Presents the accepted state again with focus on `target`, when it names a control.
    void update_focus(const std::optional<std::string>& target) {
        auto result = call([&] {
            return runtime.update([&](ui::Change& change) {
                change.set(shown, std::make_shared<const State>(state));
                if (target) change.focus(*target);
            });
        });
        if (!result && target) refresh();
    }
    std::string id_of(NodeHandle node) const {
        const auto& id = view.tree->get(node)->id;
        require(id.has_value(), "Inspector dispatchers need author IDs");
        return *id;
    }
    // Focuses a node a host dispatcher named in the current presentation.
    void focus_node(NodeHandle node) { focus_id(id_of(node)); }
    // Focuses `id` when it can take focus; an ineligible control leaves focus where it is.
    void try_focus(std::string_view id) {
        (void)call([&] { return runtime.update([&](ui::Change& change) { change.focus(std::string(id)); }); });
    }
    void close_menu() {
        state.menu = OpenMenu::none;
        cancel_pointers();
        refresh();
    }
    // Ends every press the runtime holds, so a release activates nothing, as a popup closing under it does.
    void cancel_pointers() {
        for (const auto pointer : pressed_pointers)
            (void)call(
                [&] { return runtime.dispatch({time, PointerCancel{PointerId{pointer}}}, CommandSource::pointer); });
    }
    // Input the runtime routes; a command it runs must succeed.
    void forward(const InputEvent& event, CommandSource source) {
        const auto result = take(call([&] { return runtime.dispatch(event, source); }));
        for (const auto& execution : result.executions) checked(execution.outcome);
    }
    // Pointer and wheel input for the runtime. A click's modifiers choose how it changes the Hierarchy selection;
    // a press on the Scene toggle focuses its row, a press on a property caption focuses the control it labels,
    // and a press that moves focus reveals the focused control. A scrub's numeric command reports its feedback.
    // Returns whether the runtime took the input.
    bool point(const InputEvent& event, CommandSource source) {
        const auto before = runtime.focused();
        std::optional<std::string> redirect;
        const auto* down = std::get_if<PointerDown>(&event.data);
        if (down && down->button == PointerButton::primary)
            if (const auto target = take(hit_test(view.hit(), down->position)).target) {
                if (const auto pressed = runtime.press_target(down->position);
                    pressed && pressed->starts_with("hierarchy-toggle-"))
                    redirect = "hierarchy-item-" + pressed->substr(17);
                else if (const auto labelled = take(label_target(*view.tree, *target)))
                    redirect = id_of(*labelled);
            }
        if (const auto* up = std::get_if<PointerUp>(&event.data)) selection_request = selection_gesture(up->modifiers);
        const auto selected = state.selected;
        auto result = take(call([&] { return runtime.dispatch(event, source); }));
        selection_request.reset();
        for (const auto& execution : result.executions) {
            const auto field = number_command(execution.invocation.command);
            if (!field) {
                checked(execution.outcome);
                continue;
            }
            edit_diagnostics = execution.outcome.diagnostics;
            report(number_fields[*field].name, selected, edit_diagnostics, number_fields[*field].range);
        }
        if (redirect)
            try_focus(*redirect);
        else if (down && runtime.focused() != before && runtime.focused())
            focus_id(*runtime.focused());
        return result.consumed;
    }
    // `range` names the bounds of a rejected numeric field.
    void report(std::string_view operation, std::string_view item, const std::vector<Diagnostic>& diagnostics,
                std::optional<ui::NumberRange> range = {}) {
        const auto previous = std::exchange(feedback, std::string());
        if (diagnostics.empty()) {
            if (!previous.empty()) show_feedback();
            return;
        }
        feedback = std::string(operation) + " could not finish. ";
        const auto& code = diagnostics.front().code;
        if (code == "text_too_long")
            feedback += "Text must fit within 4096 UTF-8 bytes.";
        else if (code == "multiline_text")
            feedback += "Use a single line for the name.";
        else if ((code == "number_syntax" || code == "number_out_of_range") && range)
            feedback += "Enter a number from " + ui::format_number(range->minimum) + " to " +
                        ui::format_number(range->maximum) + ".";
        else if (code == "invalid_utf8" || code == "invalid_utf16" || code == "clipboard_nul")
            feedback += "Use valid Unicode text.";
        else if (code == "file_dialog_stale")
            feedback += "The texture changed while the chooser was open.";
        else if (code == "file_dialog_unavailable")
            feedback += "No file chooser is available.";
        else if (operation == "Restoring the panel layout")
            feedback += "The panels are in their default layout.";
        else
            feedback += "Try again.";
        if (feedback != previous) show_feedback();
        for (const auto& diagnostic : diagnostics)
            std::cerr << operation << " for " << item << ": " << diagnostic.code << " at " << diagnostic.path << ": "
                      << diagnostic.message << '\n';
    }
    // Shows the feedback as the error notice, or removes that notice once the feedback is clear. Presenting it
    // publishes the accepted state again with the notice; when even that cannot be presented, such as while text
    // measurement fails, the view stays as it was and the notice appears with the next view. The native host then
    // shows the feedback in the window title instead.
    void show_feedback() {
        state.notify("feedback", feedback.empty()
                                     ? std::nullopt
                                     : std::optional(Notice{"feedback", ui::ToastSeverity::error, feedback}));
        (void)call([&] {
            return runtime.update([&](ui::Change& change) { change.set(shown, std::make_shared<const State>(state)); });
        });
    }
    // The Display color swatch is a copy source while its panel is closed. Every other Hierarchy row whose color
    // differs accepts its color, so the drag's accepting targets are the rows a drop changes.
    static DragDropScope color_scope(const State& state) {
        DragDropScope scope;
        if (state.section == "display" && state.menu == OpenMenu::none)
            scope.sources.push_back({"display-color", std::string(color_payload), {.copy = true}});
        const auto& item = state.item();
        for (const auto& other : state.items)
            if (other.id != item.id && other.color != item.color)
                scope.targets.push_back({"hierarchy-item-" + other.id, {std::string(color_payload)}, {.copy = true}});
        return scope;
    }
    // The host's marks on each presentation the runtime styles: a Display color drag marks the rows a drop could
    // recolor and the one under the pointer.
    void mark(const UiTree& tree, InteractionState& marks) const {
        const auto drag = color_drag.read();
        if (!drag) return;
        for (const auto& over : drag->targets)
            if (const auto row = tree.find(over.target)) marks.drop_targets.push_back(*row);
        if (drag->target) marks.drop_over = tree.find(drag->target->target);
    }
    // Typed text joins per field and item; other edits join only within one input gesture.
    std::string merge_key(std::string_view command) const {
        return std::string(command) + '/' + state.selected + '/' +
               (typing ? std::string("typing") : std::to_string(gesture_serial));
    }
    static void checked(const CommandOutcome& outcome) {
        if (outcome.status == CommandOutcomeStatus::success) return;
        require(!outcome.diagnostics.empty(), "Inspector command failed without diagnostics");
        (void)take(Result<int>{std::nullopt, outcome.diagnostics});
    }
    void set_amount(int value, CommandSource source) {
        if (value == state.item().amount) return;
        amount = value;
        const auto outcome = outcome_of(call([&] { return runtime.invoke("item.amount", {}, source); }));
        amount.reset();
        checked(outcome);
    }
};

// Japanese names with Latin words for every item, and notes of both that wrap.
void mix_text(App& app) {
    const auto replace = [&](std::string text) {
        app.input({0us, KeyDown{Key::a, {.control = true}}});
        app.input({0us, kumihimo::TextInput{std::move(text)}});
    };
    std::size_t number = 0;
    for (const auto& item : std::vector(app.state.items)) {
        app.action("hierarchy-item-" + item.id);
        app.action("tool-rename");
        replace("\xe5\xb1\x8b\xe4\xb8\x8a\xe3\x82\xab\xe3\x83\xa1\xe3\x83\xa9 Camera " + // Rooftop camera.
                std::to_string(number++));
    }
    app.action("hierarchy-item-cube");
    app.focus_id("notes");
    replace(
        "\xe5\xb1\x8b\xe4\xb8\x8a\xe3\x81\xae Camera \xe3\x81\xa7 office \xe3\x82\x92\xe6\x92\xae\xe5\xbd\xb1\xe3\x81\x99"
        "\xe3\x82\x8b\xe3\x80\x82Wide angle \xe3\x81\xae\xe8\xa8\xad\xe5\xae\x9a\xe3\x82\x92\xe5\xa4\x89\xe6\x9b\xb4"
        "\xe3\x81\x97\xe3\x81\xaa\xe3\x81\x84\xe3\x80\x82");
}

#ifdef KUMIHIMO_EXAMPLE_LIBRARY
} // namespace

namespace kumihimo::examples {
struct InspectorScreen::Impl {
    App app;
};
InspectorScreen::InspectorScreen(FrameProfiler* profiler, const reference_fonts::Fonts* fonts, bool mixed)
    : impl_(new Impl{App(default_extra_items, profiler, fonts)}) {
    impl_->app.prepare_paint = {}; // The host prepares the glyphs, at its own scale.
    if (mixed) mix_text(impl_->app);
}
InspectorScreen::~InspectorScreen() = default;
Size InspectorScreen::viewport() const { return impl_->app.viewport; }
const UiDrawList& InspectorScreen::paint() const { return impl_->app.view.paint; }
std::size_t InspectorScreen::elements() const { return impl_->app.view.inspection.elements.size(); }
void InspectorScreen::hover(std::string_view id, std::chrono::microseconds at) {
    auto& app = impl_->app;
    app.input({at, PointerMove{{1}, app.view.center(id)}}, CommandSource::pointer);
    app.advance(std::chrono::duration<double>(at).count());
}
} // namespace kumihimo::examples
#else

// The source and insertion point of the Hierarchy row drag the runtime presents.
std::optional<std::string> drag_source(const App& app) {
    const auto row = app.dragged_row();
    return row ? std::optional(row->source) : std::nullopt;
}
std::optional<CollectionDropTarget> drop_target(const App& app) {
    const auto row = app.dragged_row();
    return row ? row->target : std::nullopt;
}
// Where a drop of the panel tab drag the runtime presents would put the panel.
std::optional<DockDropTarget> dock_drop(const App& app) {
    const auto tab = app.dragged_tab();
    return tab ? tab->target : std::nullopt;
}

void search_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto press = [&](std::string_view id) {
        const auto point = app.view.reachable(id);
        input(PointerDown{{1}, point}, CommandSource::pointer);
        input(PointerUp{{1}, point}, CommandSource::pointer);
    };
    const auto rows = [&] {
        std::vector<std::string> shown;
        for (const auto& item : app.state.items)
            if (const auto node = app.view.tree->find("hierarchy-item-" + item.id);
                node && app.view.styles[node->index].display != Display::none)
                shown.push_back(item.id);
        return shown;
    };
    const auto shown = [&](std::string_view id) {
        const auto node = app.view.tree->find(id);
        return node && app.view.styles[node->index].display != Display::none;
    };
    using Rows = std::vector<std::string>;
    const auto all = rows();
    const auto& box = app.observed("search");
    require(box.role == SemanticRole::search_input && box.name == "Search hierarchy" && box.value == "" &&
                box.actions == std::vector<SemanticAction>{{"activate", "hierarchy.search"}} &&
                shown("search-placeholder") && !shown("search-clear") && all.size() == app.state.items.size(),
            "The Hierarchy search box must start empty with its placeholder and every row");
    const auto search = app.view.box("search").border_box, tree = app.view.box("hierarchy").border_box;
    require(search.size.height == search_height && tree.origin.y == search.origin.y + search_height + search_gap &&
                search.size.width == tree.size.width,
            "The search box must sit above the tree across the pane");

    // Control+F reaches the box from a row; typing filters without an edit history entry.
    app.focus_id("hierarchy-item-camera");
    input(KeyDown{Key::f, {.control = true}});
    require(app.focused_on("search"), "Control+F must focus the search box");
    input(kumihimo::TextInput{"SPH"});
    require(rows() == Rows{"scene", "sphere"} && app.observed_value("search") == "SPH" &&
                !shown("search-placeholder") && shown("search-clear") &&
                app.observed("hierarchy-item-scene").expanded == true && !app.state.history.can_undo() &&
                app.state.selected == "cube" && app.state.selection.keys == std::vector<std::string>{"cube"} &&
                app.view.tree->find("name"),
            "Typing must filter rows case-insensitively, keep the selection and record no history");
    input(KeyDown{Key::down});
    require(app.focused_on("hierarchy-item-sphere"), "Down must move from the search box to the first match");
    input(Activate{});
    require(app.state.selected == "sphere" && rows() == Rows{"scene", "sphere"}, "A filtered row must select as usual");

    // Disclosure follows Scene's flag; reordering waits for Clear search.
    const auto order = [&] {
        Rows ids;
        for (const auto& item : app.state.items) ids.push_back(item.id);
        return ids;
    };
    const auto before = order();
    const auto executions = app.executions;
    input(KeyDown{Key::down, {.alt = true}});
    const auto from = app.view.reachable("hierarchy-item-sphere");
    input(PointerDown{{1}, from}, CommandSource::pointer);
    input(PointerMove{{1}, {from.x, from.y + 40}}, CommandSource::pointer);
    require(!drag_source(app) && !app.reordering(), "A filtered Hierarchy must not start a reorder drag");
    input(PointerUp{{1}, {from.x, from.y + 40}}, CommandSource::pointer);
    require(order() == before && app.executions == executions, "Alt+Down and dragging must not reorder while filtered");
    app.focus_id("hierarchy-item-scene");
    input(KeyDown{Key::left});
    require(!app.state.expanded && rows() == Rows{"scene"} && !shown("hierarchy-item-sphere"),
            "Left must collapse Scene while filtered");
    input(KeyDown{Key::right});
    require(app.state.expanded && shown("hierarchy-item-sphere"), "Right must expand Scene again");

    // Control+F selects the query, so typing replaces it; Control+A then adds the visible rows.
    input(KeyDown{Key::f, {.control = true}});
    require(app.state.search.anchor == 0 && app.state.search.caret == 3, "Control+F must select the query");
    input(kumihimo::TextInput{"light"});
    require(rows() == Rows{"scene", "light"}, "Typing must replace the selected query");
    app.focus_id("hierarchy-item-light");
    input(KeyDown{Key::a, {.control = true}});
    require(app.state.selection.keys == std::vector<std::string>{"scene", "light", "sphere"} &&
                app.observed("hierarchy-item-light").selected == true,
            "Control+A must add only the visible rows and keep hidden selected items");

    // A query that matches nothing leaves an empty tree with a message; Down stays in the box.
    app.focus_id("search");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"zzz"});
    require(rows().empty() && shown("hierarchy-empty") && app.observed("hierarchy").role == SemanticRole::tree,
            "No match must leave an empty tree and say so");
    input(KeyDown{Key::down});
    require(app.focused_on("search"), "Down without rows must keep focus in the search box");

    // Escape clears; a second Escape does nothing.
    input(KeyDown{Key::escape});
    require(rows() == all && app.state.search.text.empty() && app.focused_on("search") && !shown("search-clear") &&
                !app.view.tree->find("hierarchy-empty"),
            "Escape must clear the query and restore every row");
    const auto cleared = app.executions;
    input(KeyDown{Key::escape});
    require(app.executions == cleared, "Escape on an empty query must do nothing");

    // The clear part empties the query from the pointer and focuses the box.
    input(kumihimo::TextInput{"cam"});
    app.focus_id("hierarchy-item-camera");
    press("search-clear");
    require(rows() == all && app.state.search.text.empty() && app.focused_on("search"),
            "A press on the clear part must empty the query and focus the box");

    // Starting a search expands a collapsed Scene; Undo leaves the query alone.
    app.action("hierarchy-item-cube");
    app.focus_id("name");
    input(KeyDown{Key::end});
    input(kumihimo::TextInput{"y"});
    app.focus_id("hierarchy-item-scene");
    input(KeyDown{Key::left});
    require(!app.state.expanded, "Scene must collapse");
    app.focus_id("search");
    input(kumihimo::TextInput{"cube"});
    require(app.state.expanded && rows() == Rows{"scene", "cube"}, "Starting a search must reveal matching children");
    input(KeyDown{Key::z, {.control = true}});
    require(app.state.item().name.text == "Cube" && app.state.search.text == "cube" && rows() == Rows{"scene", "cube"},
            "Undo must restore item data and keep the query");
    input(KeyDown{Key::escape});

    // The IME filters only once its result is committed; paste joins the query.
    app.ime({ImeStep::Kind::start});
    app.ime({ImeStep::Kind::update, "\xe3\x81\x8b", 3}); // ka
    require(app.observed_value("search") == "\xe3\x81\x8b" && rows() == all && !shown("search-placeholder"),
            "Preedit must show in the box without filtering");
    app.ime({ImeStep::Kind::commit, "\xe3\x82\xab"}); // katakana ka
    require(app.state.search.text == "\xe3\x82\xab" && rows().empty(), "A committed result must filter");
    input(KeyDown{Key::escape});
    app.clipboard_read = []() -> Result<std::string> { return {std::string("Extra 1"), {}}; };
    input(KeyDown{Key::v, {.control = true}});
    require(rows() == Rows{"scene", "extra1", "extra10", "extra11"} && app.clipboard_diagnostics.empty(),
            "Paste must edit the query");
}

SemanticSnapshot accepted_semantics(App& app);

// Check items: host-run work shows a Spinner, then determinate progress below the Hierarchy while the
// rest of the application stays usable, lists its findings as rows that select their item, cancels and
// closes. Progress and the Spinner's steps follow host time only through App::advance.
void notice_smoke() {
    App app;
    const auto shown = [&](std::string_view id) { return app.view.tree->find(id).has_value(); };
    const auto command = [&](std::string_view id) { return take(app.view.commands.lookup(id)).state; };
    require(app.state.notices.empty() && app.view.box("notices").border_box.size.height == 0 && !app.waiting() &&
                !command("notice.dismiss.result").enabled &&
                command("notice.dismiss.result").disabled_reason == "No such notice is shown." && !app.advance(1),
            "Launch shows no notice and offers no dismissal");

    // Reset reports what it changed as a status notice with Undo, without taking focus.
    app.action("enabled");
    require(!app.state.item().enabled, "Notice fixture must turn Cube off");
    app.focus_id("tool-reset");
    app.action("tool-reset");
    const auto& result = app.observed("notices-result");
    require(result.role == SemanticRole::status && result.name == "Reset Cube's properties." && !result.focusable &&
                result.actions.empty() && app.observed("notices-result-action").name == "Undo" &&
                app.observed("notices-result-dismiss").name == "Dismiss" && command("notice.dismiss.result").enabled &&
                app.focused_id() == "tool-reset" && app.waiting(),
            "Reset must show a status notice with Undo and Dismiss and keep focus where it was");
    const auto stack = app.view.box("notices").border_box;
    const auto window = app.view.box("application").border_box;
    const auto status = app.view.box("status").border_box;
    require(std::abs(stack.origin.x + stack.size.width - (window.origin.x + window.size.width - 16)) < .01f &&
                std::abs(stack.origin.y + stack.size.height - (status.origin.y - 16)) < .01f &&
                std::abs(stack.size.width - 320) < .01f && app.view.box("menubar").border_box.size.height > 0,
            "The notices sit 16 units inside the window's right edge and above the status bar");
    (void)app.view.reachable("notices-result-message");
    (void)app.view.reachable("notices-result-action");

    // Undo from the notice undoes the reported edit; the notice leaves with it and focus moves to the row.
    const auto point = app.view.reachable("notices-result-action");
    app.input({0us, PointerDown{{1}, point}}, CommandSource::pointer);
    app.input({0us, PointerUp{{1}, point}}, CommandSource::pointer);
    require(!app.state.item().enabled && app.state.notices.empty() && app.focused_id() == "hierarchy-item-cube" &&
                app.state.history.can_redo(),
            "Undo in the notice must undo Reset, remove the notice and focus the shown row");

    // A later edit replaces the edit the notice reports, so the notice and its Undo leave.
    app.action("tool-reset");
    require(shown("notices-result"), "Reset again must report again");
    app.action("enabled");
    require(app.state.notices.empty(), "A later edit must remove the result notice");

    // Result notices expire toast_seconds after the first advance that shows them.
    app.action("tool-reset");
    const auto reset = app.state.items;
    require(!app.advance(10) && !app.advance(14.9) && shown("notices-result"), "A result notice must stay 5 seconds");
    require(app.advance(15) && app.state.notices.empty() && !app.waiting() && app.state.items == reset,
            "An expired result notice must leave without changing items");

    // While focus is on one of its buttons, the notice's time starts again.
    app.action("enabled");
    app.action("tool-reset");
    (void)app.advance(20);
    app.focus_id("notices-result-dismiss");
    require(!app.advance(26) && shown("notices-result"), "A focused notice must not expire");
    app.focus_id("tool-reset");
    require(!app.advance(30.9) && app.advance(31) && app.state.notices.empty(),
            "Its time must start again from the last advance while it was focused");

    // Dismiss removes the notice without changing history.
    app.action("enabled");
    app.action("tool-reset");
    const auto cursor = app.state.history.cursor;
    const auto dismissed = app.state.items;
    app.action("notices-result-dismiss");
    require(app.state.notices.empty() && app.state.history.cursor == cursor && app.state.items == dismissed,
            "Dismiss must remove the notice and keep history");

    // An edit that cannot finish shows an alert notice below the result, which stays until fixed or dismissed.
    app.action("enabled");
    app.action("tool-reset");
    app.focus_id("scale");
    app.input({0us, KeyDown{Key::a, {.control = true}}});
    app.input({0us, kumihimo::TextInput{"2,5"}});
    app.input({0us, KeyDown{Key::enter}});
    const auto& error = app.observed("notices-feedback");
    require(error.role == SemanticRole::alert && error.name == "Scale could not finish. Enter a number from 0 to 10." &&
                app.observed("notices-feedback-dismiss").name == "Dismiss" && !shown("notices-feedback-action") &&
                app.feedback_shown() && app.focused_id() == "scale",
            "A rejected edit must show an alert notice and keep focus in the field");
    require(app.view.box("notices-feedback").border_box.origin.y > app.view.box("notices-result").border_box.origin.y,
            "Newer notices appear below older ones");
    (void)app.advance(100);
    require(app.advance(106) && shown("notices-feedback") && !shown("notices-result"),
            "The result expires while the error notice stays");
    app.action("notices-feedback-dismiss");
    require(app.state.notices.empty() && app.feedback.empty() && app.state.item().scale_draft.text == "2,5",
            "Dismissing the error notice must clear its feedback and keep the draft");
    app.focus_id("scale");
    app.input({0us, KeyDown{Key::enter}});
    require(app.feedback_shown(), "Another rejection shows the notice again");
    app.input({0us, KeyDown{Key::escape}});
    require(app.state.notices.empty() && app.feedback.empty(), "Fixing the draft must remove the error notice");

    // A Display color drop reports both items.
    for (auto& item : app.state.items)
        if (item.id == "cube") item.color = HsvColor{200, .5, .8};
    app.refresh();
    require(app.copy_color("light", "cube").status == CommandOutcomeStatus::success &&
                app.observed("notices-result").name == "Copied Cube's Display color to Light.",
            "A Display color drop must report both items");

    // Popups and the palette cover the notices.
    require(app.open_palette(CommandSource::keyboard) && app.state.palette, "The palette must open");
    const auto covered = take(hit_test(app.view.hit(), app.view.center("notices-result-action"))).target;
    require(!covered || !app.view.contains(*app.view.tree->find("notices"), *covered),
            "The palette must cover the notices");
    app.input({0us, KeyDown{Key::escape}});

    // In the narrow window the notices keep their width inside it.
    app.resize({492, default_viewport.height});
    const auto narrow = app.view.box("notices").border_box;
    require(narrow.origin.x >= 0 && std::abs(narrow.origin.x + narrow.size.width - (492 - 16)) < .01f,
            "The notices must fit the narrow window");
    (void)app.view.reachable("notices-result-dismiss");
    std::cout << "Inspector notices: Reset and color results, Undo, later edits, expiry, focus, Dismiss, errors, "
                 "palette coverage and narrow window passed.\n";
}

void notice_motion_smoke() {
    App app;
    const auto layer_opacity = [](const UiDrawList& list) {
        for (const auto& command : list.commands)
            if (const auto* layer = std::get_if<PushLayer>(&command)) return layer->opacity;
        return 0.f;
    };
    app.present(0);
    app.action("enabled");
    app.action("tool-reset");
    const auto point = app.view.reachable("notices-result-dismiss");
    app.present(1);
    const auto entering = layer_opacity(app.present(1.09));
    require(entering > 0 && entering < 1 && app.presence.running(1.09) &&
                app.observed("notices-result").role == SemanticRole::status,
            "The notice enters as one layer while its status and controls are already present");
    app.focus_id("notices-result-dismiss");
    app.present(1.2);
    app.action("notices-result-dismiss");
    const auto exiting = layer_opacity(app.present(1.275));
    const auto half_exit = layer_opacity(app.present(1.35));
    require(exiting == 1 && half_exit > 0 && half_exit < 1 && app.presence.running(1.35) &&
                !app.view.tree->find("notices-result") && !app.view.tree->find("notices-result-dismiss") &&
                !take(app.view.commands.lookup("notice.dismiss.result")).state.enabled &&
                app.focused_id() == "hierarchy-item-cube" && take(hit_test(app.view.hit(), point)).target,
            "The exiting pixels do not keep the notice, command, focus or pointer target alive");
    require(&app.present(1.5) == &app.view.paint && !app.presence.running(1.5),
            "A settled exit releases its paint and stops requesting frames");
}

// The status bar along the bottom of the window reports the selection, a running check, the edit history and
// the item count. It records no history, takes no focus and has no actions.
void status_bar_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto status = [&](std::string_view key) {
        const auto id = "status-" + std::string(key);
        return app.view.tree->find(id) ? app.observed(id).name : std::string();
    };
    const auto& bar = app.observed("status");
    require(bar.role == SemanticRole::status_bar && bar.name == "Status" && !bar.focusable && bar.actions.empty(),
            "The status bar is a named status_bar without focus or actions");
    require(status("selection") == "Cube selected" && status("check").empty() && status("history") == "No edits" &&
                status("items") == "17 items" && app.observed("status-items").role == SemanticRole::text,
            "At launch the status bar reports Cube, no edits and every item");
    const auto window = app.view.box("application").border_box;
    const auto strip = app.view.box("status").border_box;
    const auto workspace = app.view.box("workspace").border_box;
    const auto items = app.view.box("status-items").border_box;
    require(strip.size == Size{960, status_bar_height} && strip.origin.y + strip.size.height == window.size.height &&
                workspace.origin.y + workspace.size.height == strip.origin.y &&
                app.view.box(std::string(dock_id)).border_box.size.height == 360 - 72 &&
                std::abs(items.origin.x + items.size.width - (960 - 8)) < .01f &&
                app.view.box("status-selection").border_box.origin.x == 8,
            "The status bar spans the bottom of the window below a workspace of the same size as before");

    // The history item counts the edits done and undone.
    app.action("enabled");
    require(status("history") == "1 edit", "An edit is counted");
    app.action("tool-reset");
    require(status("history") == "2 edits", "Each edit is counted");
    app.action("tool-undo");
    require(status("history") == "1 edit, 1 undone", "Undo moves an edit to the undone count");
    app.action("tool-undo");
    require(status("history") == "No edits, 2 undone", "Every edit can be undone");
    app.action("tool-redo");
    require(status("history") == "1 edit, 1 undone", "Redo counts the edit again");

    // The selection item counts the selected items, and the name of a single one.
    app.focus_id("hierarchy-item-light");
    input(KeyDown{Key::space, {.control = true}});
    require(app.state.selection.keys.size() == 2 && status("selection") == "2 items selected",
            "Adding a row reports how many items are selected");
    app.action("hierarchy-item-light");
    require(status("selection") == "Light selected", "A single selection reports the item's name");
    app.action("tool-rename");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"Lamp"});
    require(status("selection") == "Lamp selected", "The selection reports the shown item's current name");

    // While searching, the item count reports how many items match. The query records no history.
    const auto history = app.state.history.entries.size();
    app.focus_id("hierarchy-item-camera");
    input(KeyDown{Key::f, {.control = true}});
    input(kumihimo::TextInput{"extra 1"});
    require(status("items") == "3 of 17 items match" && app.state.history.entries.size() == history,
            "A search reports how many items match");
    input(KeyDown{Key::escape});
    require(status("items") == "17 items", "Clearing the search reports every item again");

    // A check reports its progress here too, even while the Hierarchy panel is hidden behind the Inspector's tab.
    require(app.dock("hierarchy", "right", DockPlacement::center, CommandSource::agent).status ==
                CommandOutcomeStatus::success,
            "The Hierarchy joins the Inspector's tabs");
    app.action("dock-stack-right-tab-inspector");
    require(app.invoke("check.start").status == CommandOutcomeStatus::success, "Check items must run");
    require(!app.view.tree->find("check-status") && status("check") == "Collecting items",
            "The status bar reports the check while its panel is hidden");
    const double start = 3;
    (void)app.advance(start);
    require(app.advance(start + check_collect_seconds + .01) && status("check") == "Checking items: 0 of 17",
            "The status bar counts the checked items");
    (void)app.advance(start + check_collect_seconds + 3 * check_step_seconds + .02);
    require(status("check") == "Checking items: 3 of 17", "Each checked item is counted");
    require(app.invoke("check.cancel").status == CommandOutcomeStatus::success &&
                status("check") == "Cancelled after 3 of 17 items",
            "A cancelled check reports how far it got");
    require(app.invoke("check.close").status == CommandOutcomeStatus::success && status("check").empty(),
            "Closing the results removes the check item");
    require(app.invoke("check.start").status == CommandOutcomeStatus::success, "Check items must run again");
    (void)app.advance(10);
    (void)app.advance(10 + check_collect_seconds + 17 * check_step_seconds + .1);
    require(!app.working() && status("check") == "Checked 17 items: no issues", "A finished check reports its summary");
    require(app.invoke("dock.reset").status == CommandOutcomeStatus::success && app.view.tree->find("check-result") &&
                app.text_of("check-result") == status("check"),
            "The summary matches the check's panel");

    // In a narrow window the trailing items keep the right edge and the leading items keep one line.
    const auto line = app.view.box("status-selection").border_box.size.height;
    app.resize({492, default_viewport.height});
    const auto narrow = app.view.box("status").border_box;
    const auto count = app.view.box("status-items").border_box;
    const auto leading = app.view.box("status-leading").border_box;
    require(narrow.size == Size{492, status_bar_height} &&
                std::abs(count.origin.x + count.size.width - (492 - 8)) < .01f &&
                leading.origin.x + leading.size.width <= app.view.box("status-trailing").border_box.origin.x &&
                app.view.box("status-check").border_box.size.height == line,
            "A narrow status bar clips its leading items and keeps the trailing ones");
    std::cout << "Inspector status bar: role, placement, history, selection, search, check while hidden, summary and "
                 "narrow window passed.\n";
}
// The Breadcrumb at the top of the property card shows the path from Scene to the shown item. Scene's step
// selects Scene alone, records no history and moves focus to Scene's Hierarchy row.
void breadcrumb_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto focused = [&](std::string_view id) { return app.view.focused == app.view.tree->find(id); };
    // The roles and names of the path's entries, in order, with "*" marking a step's select action.
    const auto steps = [&] {
        const auto& nodes = app.view.inspection.semantics.nodes;
        const auto path = static_cast<std::uint32_t>(&app.observed("path") - nodes.data());
        std::vector<std::string> result;
        for (const auto& node : nodes) {
            if (node.parent != path) continue;
            auto entry = node.role == SemanticRole::separator ? std::string("|") : node.name;
            if (node.role == SemanticRole::button && node.actions.size() == 1 &&
                node.actions[0].action == "select." + node.id->substr(5))
                entry = "*" + entry;
            result.push_back(std::move(entry));
        }
        return result;
    };
    using Steps = std::vector<std::string>;
    const auto& path = app.observed("path");
    require(path.role == SemanticRole::breadcrumb && path.name == "Item path" && !path.focusable &&
                path.actions.empty(),
            "The path is a named breadcrumb without focus or actions");
    require(steps() == Steps{"*Scene", "|", "Cube"} && app.observed("path-cube").role == SemanticRole::text &&
                !app.observed("path-cube").focusable && app.observed("path-scene").focusable,
            "At launch the path shows Scene as a step and Cube as the current location");
    const auto card = app.view.box("item-card").content_box();
    const auto crumbs = app.view.box("path").border_box;
    const auto selected = app.view.box("selected").border_box;
    require(crumbs.origin == card.origin && crumbs.size.width == card.size.width &&
                crumbs.origin.y + crumbs.size.height + 12 == selected.origin.y &&
                app.view.box("path-cube").border_box.size.height == app.view.box("path-scene").border_box.size.height,
            "The path spans the top of the card above the Selected button, its steps one height");
    require(selected.origin.x == card.origin.x && selected.size.width < card.size.width / 2,
            "The fit-content Selected button must be as wide as its label, not the card");

    // Tab reaches the Scene step after the Inspector panel's close button and before the Selected button.
    app.focus_id("dock-stack-right-close");
    input(KeyDown{Key::tab});
    require(focused("path-scene"), "Tab enters the card at the Scene step");
    input(KeyDown{Key::tab});
    require(focused("selected"), "Tab moves on to the Selected button");
    input(KeyDown{Key::tab, {.shift = true}});
    require(focused("path-scene"), "Shift+Tab returns to the Scene step");

    // Activating the Scene step selects Scene alone, shows it and focuses its row, without history.
    app.focus_id("hierarchy-item-light");
    input(KeyDown{Key::space, {.control = true}});
    require(app.state.selection.keys.size() == 2 && app.state.selected == "light" &&
                steps() == Steps{"*Scene", "|", "Light"},
            "The path follows the shown item of a multiple selection");
    const auto history = app.state.history.entries.size();
    const auto executions = app.executions;
    app.focus_id("path-scene");
    input(Activate{});
    require(app.executions == executions + 1 && app.state.selection.keys == std::vector<std::string>{"scene"} &&
                app.state.selected == "scene" && focused("hierarchy-item-scene") &&
                app.state.history.entries.size() == history,
            "The Scene step selects Scene alone through one command and focuses its row");
    require(steps() == Steps{"Scene"} && app.observed("path-scene").role == SemanticRole::text &&
                app.observed("selected").name == "Selected: scene" &&
                app.observed("status-selection").name == "Scene selected",
            "Scene's own path is Scene alone, a text entry");

    // A click on the Scene step does the same.
    app.action("hierarchy-item-sphere");
    require(steps() == Steps{"*Scene", "|", "Sphere"}, "Selecting a row shows its path");
    const auto point = app.view.reachable("path-scene");
    input(PointerDown{{1}, point}, CommandSource::pointer);
    input(PointerUp{{1}, point}, CommandSource::pointer);
    require(app.state.selected == "scene" && focused("hierarchy-item-scene"),
            "A click on the Scene step selects Scene and focuses its row");

    // Steps show the items' current names, and an erased name shows the item's ID.
    app.action("hierarchy-item-camera");
    app.action("tool-rename");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"Main camera"});
    require(steps() == Steps{"*Scene", "|", "Main camera"}, "The current location shows the renamed item");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{std::string(31, 'c') + "\xe3\x81\x82\xe3\x81\x84"});
    require(steps() == Steps{"*Scene", "|", std::string(31, 'c') + "\xe3\x81\x82\xe3\x81\x84"},
            "A long name stays whole in the path's semantics");
    const auto one_line = [&](std::string_view id, std::string_view within) {
        const auto text = app.view.box(id).border_box, room = app.view.box(within).content_box();
        return text.size.height < 30 && text.origin.x + text.size.width <= room.origin.x + room.size.width + .01f;
    };
    require(one_line("path-camera", "path") && one_line("hierarchy-label-camera", "hierarchy-item-camera"),
            "A long name stays on one line inside its path and its row");
    input(KeyDown{Key::a, {.control = true}});
    input(KeyDown{Key::backspace});
    require(app.state.item().name.text.empty() && steps() == Steps{"*Scene", "|", "camera"},
            "An erased name shows the item's ID");
    app.action("path-scene");
    app.action("tool-rename");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"Stage"});
    app.action("hierarchy-item-cube");
    require(steps() == Steps{"*Stage", "|", "Cube"}, "The Scene step shows Scene's current name");

    // With the Hierarchy behind the Inspector's tab, the step still selects Scene; no row takes focus.
    require(app.dock("hierarchy", "right", DockPlacement::center, CommandSource::agent).status ==
                CommandOutcomeStatus::success,
            "The Hierarchy joins the Inspector's tabs");
    app.action("dock-stack-right-tab-inspector");
    app.focus_id("path-scene");
    input(Activate{});
    require(app.state.selected == "scene" && !app.view.tree->find("hierarchy-item-scene") && steps() == Steps{"Stage"},
            "The step selects Scene while the Hierarchy is hidden");
    require(app.invoke("dock.reset").status == CommandOutcomeStatus::success, "The panels return");

    // In the narrow window the path still fits the card.
    app.action("hierarchy-item-extra11");
    app.resize({492, default_viewport.height});
    const auto narrow = app.view.box("item-card").content_box();
    const auto current = app.view.box("path-extra11").border_box;
    require(app.view.box("path").border_box.size.width == narrow.size.width &&
                current.origin.x + current.size.width <= narrow.origin.x + narrow.size.width,
            "The narrow window keeps the whole path inside the card");
    std::cout << "Inspector breadcrumb: role, steps, placement, Tab order, keyboard and pointer navigation, names, "
                 "hidden Hierarchy and narrow window passed.\n";
}
void check_smoke() {
    App app;
    const auto shown = [&](std::string_view id) { return app.view.tree->find(id).has_value(); };
    const auto text = [&](std::string_view id) {
        return std::get<std::string>(app.view.tree->get(*app.view.tree->find(id))->properties.at("text"));
    };
    const auto command = [&](std::string_view id) { return take(app.view.commands.lookup(id)).state; };
    const auto started = [&] {
        require(app.invoke("check.start").status == CommandOutcomeStatus::success, "Check items must run");
    };
    // The opacity of a Spinner dot; the head is opaque.
    const auto dot = [&](int index) {
        return app.view.styles[app.view.tree->find("check-progress-dot-" + std::to_string(index))->index].opacity;
    };
    require(!shown("check-status") && !app.working() && command("check.start").enabled &&
                !command("check.cancel").enabled &&
                command("check.cancel").disabled_reason == "No item check is running." &&
                !command("check.close").enabled && !app.advance(1),
            "Launch shows no item check, offers only Check items and has no work to advance");
    const auto check_start = take(app.view.commands.lookup("check.start")).descriptor;
    require(check_start.label == "Check items" && check_start.category == "Hierarchy",
            "Check items is a named Hierarchy command");

    // Cube hidden while it casts shadows and Light at zero scale are the findings.
    for (auto& item : app.state.items) {
        if (item.id == "cube") item.visibility = "hidden";
        if (item.id == "light") item.scale = 0;
    }
    app.refresh();
    started();
    const auto& collecting = app.observed("check-progress");
    require(app.working() && shown("check-status") && collecting.role == SemanticRole::progress_bar &&
                collecting.name == "Collecting items" && !collecting.value && !collecting.focusable &&
                !shown("check-count") && !command("check.start").enabled &&
                command("check.start").disabled_reason == "Items are being checked." &&
                command("check.cancel").enabled && !command("check.close").enabled && shown("check-progress-ring") &&
                !shown("check-progress-track") && !shown("check-progress-value") && dot(0) == 1 && dot(1) < 1,
            "Check items first collects its items with a Spinner and a Cancel button");
    const auto spinner = app.view.box("check-progress").border_box;
    const auto label = app.view.box("check-progress-label").border_box;
    require(app.view.box("check-cancel").border_box.origin.y >= spinner.origin.y + spinner.size.height &&
                label.size.height < 1.5f * app.view.box("check-progress-ring").border_box.size.height,
            "The Spinner's label fits on one line above Cancel");
    require(app.view.box("check-status").border_box.origin.y >=
                app.view.box("hierarchy-area").border_box.origin.y +
                    app.view.box("hierarchy-area").border_box.size.height,
            "The status sits below the Hierarchy tree");

    const double start = 5;
    const auto generation = app.view.commands.generation();
    const auto collecting_semantics = accepted_semantics(app);
    require(!app.advance(start) && !app.advance(start + .05) && app.view.commands.generation() == generation,
            "The first frame starts the check's clock; nothing is new before the Spinner's next step");
    require(app.advance(start + .2) && app.view.commands.generation() > generation && dot(2) == 1 && dot(0) < 1 &&
                app.observed("check-progress").name == "Collecting items" && !app.observed("check-progress").value &&
                take(diff_semantics(collecting_semantics, accepted_semantics(app))).empty() &&
                !app.advance(start + .25),
            "Each Spinner step publishes a view that turns its head and changes no semantics");
    // Cancel keeps focus when the amount becomes known and the ProgressBar takes the Spinner's place.
    app.focus_id("check-cancel");
    require(app.advance(start + check_collect_seconds + .01) && app.focused_on("check-cancel") &&
                !shown("check-progress-ring") && shown("check-progress-track") &&
                app.observed("check-progress").name == "Checking items" &&
                app.observed("check-progress").value == "0%" && text("check-count") == "0 of 17 items" &&
                app.view.box("check-progress-fill").border_box.size.width == 0,
            "After collecting, determinate progress starts at 0%");
    const double eighth = start + check_collect_seconds + 8 * check_step_seconds + .01;
    require(app.advance(eighth) && app.observed("check-progress").value == "47%" &&
                text("check-count") == "8 of 17 items" && text("check-progress-value") == "47%",
            "Each step checks one more item and presents its percentage");
    const auto track = app.view.box("check-progress-track").border_box.size.width;
    require(std::abs(app.view.box("check-progress-fill").border_box.size.width - track * 8 / 17) < .01f,
            "The fill covers the checked share of the track");
    require(!app.advance(eighth + .01), "No item is due between steps");

    // The rest of the application stays usable while items are checked.
    app.action("hierarchy-item-sphere");
    require(app.state.selected == "sphere" && app.working(), "Selecting a row does not stop the check");

    require(app.advance(100) && !app.working() && !shown("check-progress") &&
                text("check-result") == "Checked 17 items: 2 issues" &&
                app.observed("check-issue-0").name == "Cube casts shadows while hidden" &&
                app.observed("check-issue-1").name == "Light has zero scale" && !shown("check-issue-2") &&
                command("check.start").enabled && !command("check.cancel").enabled && command("check.close").enabled,
            "A finished check lists each finding as a row");
    require(!app.advance(200), "A finished check does no more work");
    app.focus_id("check-issue-1");
    app.action("check-issue-1");
    require(app.state.selected == "light" && app.focused_on("check-issue-1"),
            "A finding's row selects its item so the Inspector shows the setting to fix");
    app.focus_id("check-close");
    app.action("check-close");
    require(!shown("check-status") && app.focused_on("hierarchy-item-light") && !command("check.close").enabled,
            "Close hides the results and returns focus to the shown item's row");

    // Cancel keeps what was checked so far; focus moves to Close in Cancel's place.
    started();
    require(!app.advance(300) && app.advance(300 + check_collect_seconds + 3 * check_step_seconds + .01) &&
                text("check-count") == "3 of 17 items",
            "A new check starts over");
    app.focus_id("check-cancel");
    app.action("check-cancel");
    require(!app.working() && text("check-result") == "Cancelled after 3 of 17 items" &&
                app.focused_on("check-close") && !app.advance(400),
            "Cancel stops the check and focuses Close");

    // Finishing while Cancel is focused also hands focus to Close.
    started();
    app.focus_id("check-cancel");
    app.advance(500);
    require(app.advance(600) && !app.working() && app.focused_on("check-close"),
            "Finishing removes Cancel and focuses Close");
    require(!app.state.history.can_undo(), "Checks change no item data and record no history");
    std::cout << "Inspector item check: Spinner and determinate progress, findings, Cancel and Close.\n";
}

void palette_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto press = [&](std::string_view id) {
        const auto point = app.view.reachable(id);
        input(PointerDown{{1}, point}, CommandSource::pointer);
        input(PointerUp{{1}, point}, CommandSource::pointer);
    };
    using Rows = std::vector<std::string>;
    // The listed commands, in row order.
    const auto rows = [&] {
        Rows ids;
        const std::string prefix = "palette-list-item-";
        for (const auto child : app.view.tree->children(*app.view.tree->find("palette-list")))
            if (const auto& id = app.view.tree->get(child)->id; id && id->starts_with(prefix))
                ids.push_back(id->substr(prefix.size()));
        return ids;
    };
    const auto active = [&] {
        for (const auto& id : rows())
            if (app.observed("palette-list-item-" + id).selected == true) return id;
        return std::string();
    };
    const auto shown = [&](std::string_view id) {
        const auto node = app.view.tree->find(id);
        return node && app.view.styles[node->index].display != Display::none;
    };
    // Presentational parts inside a row have no semantic entry of their own.
    const auto text = [&](std::string_view id) {
        return std::get<std::string>(app.view.tree->get(*app.view.tree->find(id))->properties.at("text"));
    };
    Rows declared;
    for (const auto& command : palette_commands) declared.push_back(command.command);

    // Closed, the palette is a hidden Modal; palette.open is an ordinary node-free command.
    const auto open = take(app.view.commands.lookup("palette.open"));
    require(!shown("palette") && open.state.enabled && open.descriptor.label == "Show all commands" &&
                open.descriptor.category == "View",
            "The palette must start closed with an enabled, named palette.open command");

    // Ctrl+Shift+P opens it from a Hierarchy row: focus moves to its search box and every declared command is
    // listed in declaration order. With no history, Undo and Redo are disabled, so Rename is active.
    app.focus_id("hierarchy-item-sphere");
    const auto executions = app.executions;
    input(KeyDown{Key::p, {.shift = true, .control = true}});
    const auto& dialog = app.observed("palette");
    require(app.state.palette && shown("palette") && dialog.role == SemanticRole::dialog &&
                dialog.name == "Command palette" && app.focused_on("palette-search") &&
                app.observed("palette-search").role == SemanticRole::search_input &&
                app.observed("palette-list").role == SemanticRole::list && rows() == declared &&
                active() == "item.rename" && app.executions == executions + 1 && !app.state.history.can_undo(),
            "Ctrl+Shift+P must open the palette, focused, listing every declared command");
    {
        const auto panel = app.view.box("palette-panel").border_box;
        auto paint = app.view.paint;
        const auto cast = [&](float blur, float spread) {
            return std::ranges::find_if(paint.commands, [&](const auto& command) {
                const auto* shadow = std::get_if<DrawShadow>(&command);
                return shadow && shadow->rect.size == panel.size && shadow->softness == 0 && shadow->blur == blur &&
                       shadow->spread == spread && !shadow->inset;
            });
        };
        const auto key = cast(24, -4), contact = cast(3, 0);
        require(key != paint.commands.end() && contact != paint.commands.end() && contact < key,
                "The palette panel must cast its Gaussian shadow over a contact shadow");
        {
            // The contact shadow darkens the row just below the panel's bottom edge.
            auto with = paint, without = paint;
            without.commands.erase(without.commands.begin() + (contact - paint.commands.begin()));
            for (auto* list : {&with, &without})
                std::erase_if(list->commands,
                              [](const auto& command) { return std::holds_alternative<DrawGlyphRun>(command); });
            CpuFrameCapture frames;
            const auto extent = take(capture_extent(app.viewport, 1));
            const auto lit = take(frames.capture({0, app.viewport, 1, extent, &without}));
            const auto shaded = take(frames.capture({0, app.viewport, 1, extent, &with}));
            const auto at = (std::size_t(panel.origin.y + panel.size.height + 1) * extent.width +
                             std::size_t(panel.origin.x + panel.size.width / 2)) *
                            4;
            require(shaded.pixels[at] < lit.pixels[at],
                    "The contact shadow must darken the edge just below the palette panel");
        }
        std::erase_if(paint.commands,
                      [](const auto& command) { return std::holds_alternative<DrawGlyphRun>(command); });
        auto unfiltered = paint;
        int effects = 0;
        for (auto& command : unfiltered.commands) {
            if (auto* layer = std::get_if<PushLayer>(&command); layer && layer->backdrop_blur) {
                require(layer->backdrop_blur->rect == panel && layer->backdrop_blur->radius == 12,
                        "The palette must filter the scene beneath its panel");
                ++effects;
                layer->backdrop_blur.reset();
            }
        }
        CpuFrameCapture frames;
        const auto extent = take(capture_extent(app.viewport, 1));
        const auto filtered = take(frames.capture({0, app.viewport, 1, extent, &paint}));
        const auto plain = take(frames.capture({0, app.viewport, 1, extent, &unfiltered}));
        require(
            effects == 1 && filtered != plain &&
                std::equal(filtered.pixels.begin(), filtered.pixels.begin() + extent.width * 4u, plain.pixels.begin()),
            "The palette blur must change the backdrop inside its mask and preserve the menu bar above it");
    }
    const auto& undo = app.observed("palette-list-item-edit.undo");
    require(!undo.enabled && undo.name == "Undo" && app.observed("palette-list-item-item.rename").enabled &&
                app.observed("palette-list-item-item.rename").actions ==
                    std::vector<SemanticAction>{{"activate", "item.rename"}} &&
                !app.observed("palette-list-item-item.rename").focusable &&
                text("palette-list-shortcut-edit.undo") == "Ctrl+Z" &&
                text("palette-list-category-edit.undo") == "Edit:" &&
                app.observed("palette-detail").name == "Show General and edit the shown item's display name." &&
                !take(app.view.commands.lookup("palette.open")).state.enabled,
            "Rows must carry their command's name, shortcut, category, state and action without taking focus");

    // The background is inert: a Hierarchy press, Ctrl+F, Ctrl+Z and Tab stay inside the palette.
    press("palette-search");
    const auto light = app.view.center("hierarchy-item-light");
    input(PointerDown{{1}, light}, CommandSource::pointer);
    input(PointerUp{{1}, light}, CommandSource::pointer);
    input(KeyDown{Key::f, {.control = true}});
    input(KeyDown{Key::tab});
    require(app.state.palette && app.state.selected == "cube" && app.focused_on("palette-search"),
            "Background presses, Ctrl+F and Tab must not leave the palette");

    // Typing ranks matches: a label prefix, then category matches, then Select all, whose description
    // mentions visible rows. Up/Down move the active row, wrapping, and record nothing; Enter runs it,
    // closes the palette and returns focus to the opener.
    input(kumihimo::TextInput{"vis"});
    require(rows() == Rows{"visibility.visible", "visibility.inherited", "visibility.hidden", "hierarchy.select_all"} &&
                active() == "visibility.visible" && app.observed_value("palette-search") == "vis",
            "Typing must rank the matching commands");
    input(KeyDown{Key::down});
    input(KeyDown{Key::down});
    require(active() == "visibility.hidden" &&
                app.observed("palette-detail").name == "Set the shown item's visibility.",
            "Down must move the active row");
    input(KeyDown{Key::down});
    input(KeyDown{Key::down});
    require(active() == "visibility.visible", "Down must wrap to the first row");
    input(KeyDown{Key::up});
    input(KeyDown{Key::up});
    require(active() == "visibility.hidden" && !app.state.history.can_undo(), "Up must wrap to the last row");
    input(KeyDown{Key::enter});
    require(!app.state.palette && app.state.item().visibility == "hidden" && app.state.history.can_undo() &&
                app.focused_on("hierarchy-item-sphere") && !shown("palette"),
            "Enter must run the active command, close the palette and restore focus");

    // F1 reopens it with an empty query; Undo runs from its row like Ctrl+Z.
    input(KeyDown{Key::f1});
    require(app.state.palette && app.state.palette_query.text.empty() && rows() == declared &&
                active() == "edit.undo" && app.observed("palette-list-item-edit.undo").enabled,
            "F1 must reopen the palette with an empty query and Undo enabled");
    input(kumihimo::TextInput{"undo"});
    input(KeyDown{Key::enter});
    require(!app.state.palette && app.state.item().visibility == "inherited" && app.state.history.can_redo(),
            "Undo must run from the palette");

    // A disabled command stays listed with its reason; Enter and a click run nothing.
    input(KeyDown{Key::f1});
    input(kumihimo::TextInput{"clear search"});
    const auto before = app.executions;
    require(rows() == Rows{"hierarchy.clear_search"} && active() == "hierarchy.clear_search" &&
                app.observed("palette-detail").name == "The search is empty.",
            "A disabled command must show why it cannot run");
    input(KeyDown{Key::enter});
    // A disabled row is not a pointer target; a press on it reaches nothing that runs.
    const auto row = app.view.center("palette-list-item-hierarchy.clear_search");
    input(PointerDown{{1}, row}, CommandSource::pointer);
    input(PointerUp{{1}, row}, CommandSource::pointer);
    require(app.state.palette && app.executions == before, "A disabled row must not run");

    // No match shows a message; the clear part empties the query; Escape closes through palette.close alone.
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"zzz"});
    require(rows().empty() && shown("palette-empty") && !app.view.tree->find("palette-detail"),
            "No match must leave an empty list and say so");
    input(KeyDown{Key::enter});
    press("palette-search-clear");
    require(app.state.palette_query.text.empty() && rows() == declared && app.focused_on("palette-search"),
            "The clear part must empty the query");
    const auto escaped = app.executions;
    input(KeyDown{Key::escape});
    require(!app.state.palette && app.executions == escaped + 1 && app.focused_on("hierarchy-item-sphere"),
            "Escape must close the palette through palette.close alone and restore focus");

    // A pointer click runs a row; Rename then focuses the name editor on General.
    app.action("sections-tab-display");
    input(KeyDown{Key::f1});
    input(kumihimo::TextInput{"shadow"});
    press("palette-list-item-item.shadows");
    require(!app.state.palette && !app.state.item().shadows, "A click must run the row's command");
    input(KeyDown{Key::f1});
    input(kumihimo::TextInput{"rename"});
    input(KeyDown{Key::enter});
    require(!app.state.palette && app.state.section == "general" && app.focused_on("name"),
            "Rename from the palette must show General and focus the name editor");

    // Gamepad Navigate and Activate move and run the active row.
    input(KeyDown{Key::f1});
    input(kumihimo::TextInput{"help"});
    require(rows() == Rows{"help.items", "help.editing"}, "Help commands must match");
    input(Navigate{Direction::down}, CommandSource::gamepad);
    input(Activate{}, CommandSource::gamepad);
    require(!app.state.palette && app.state.help_open.contains("editing"), "Gamepad must run the active row");

    // An agent uses the same rows: success closes the palette, and an unlisted or disabled command runs nothing.
    const auto reset = app.invoke("item.reset");
    require(reset.status == CommandOutcomeStatus::success && !app.state.palette && app.state.item().shadows,
            "An agent must run a palette command");
    const auto moved = app.invoke("item.move");
    const auto cleared = app.invoke("hierarchy.clear_search");
    require(moved.status == CommandOutcomeStatus::error && moved.diagnostics.front().code == "palette_command" &&
                cleared.status == CommandOutcomeStatus::error &&
                cleared.diagnostics.front().code == "command_disabled" &&
                cleared.diagnostics.front().message == "The search is empty." && !app.state.palette,
            "An agent must not run unlisted or disabled commands");
}

void composition_smoke() {
    using Kind = ImeStep::Kind;
    App app;
    const auto click = [&](const char* id) {
        const auto point = app.view.reachable(id);
        app.input({0us, PointerDown{{1}, point}}, CommandSource::pointer);
        app.input({0us, PointerUp{{1}, point}}, CommandSource::pointer);
    };
    const auto value_box = [&] {
        const auto parts = app.view.tree->children(*app.view.tree->find("name"));
        const auto found = std::find_if(app.view.layout->boxes.begin(), app.view.layout->boxes.end(),
                                        [&](const LayoutBox& box) { return box.node == parts[1]; });
        require(found != app.view.layout->boxes.end(), "Name value has no layout");
        return std::pair{found->content_box(), app.view.styles[parts[1].index].text.size * .5f};
    };
    app.focus_id("name");
    app.input({0us, KeyDown{Key::end}});
    const auto executions = app.executions;
    app.ime({Kind::start});
    require(app.composing() && app.state.item().name.text == "Cube" && app.edit_diagnostics.empty(),
            "Composition start must open preedit without changing committed bytes");
    app.ime({Kind::update, "\xe3\x81\xab\xe3\x81\xbb", 6});                          // niho preedit
    app.ime({Kind::update, "\xe3\x81\xab\xe3\x81\xbb\xe3\x82\x93\xe3\x81\x94", 12}); // nihongo preedit
    require(app.state.item().name.text == "Cube" && app.observed_name("hierarchy-item-cube") == "Cube" &&
                app.observed_name("name") == "Name" &&
                app.observed_value("name") == "Cube\xe3\x81\xab\xe3\x81\xbb\xe3\x82\x93\xe3\x81\x94" &&
                app.executions == executions + 3,
            "Preedit must appear only in the name editor through ordinary edit commands");
    const auto [content, advance] = value_box();
    auto caret = app.caret_rect();
    require(caret && caret->origin.x == content.origin.x + 12 * advance && caret->origin.y == content.origin.y,
            "Candidate placement must follow the preedit caret across two-cell Japanese glyphs");
    const std::string japanese = "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e"; // Japanese kanji
    app.ime({Kind::update, japanese, 3});
    caret = app.caret_rect();
    require(caret && caret->origin.x == content.origin.x + 6 * advance, "Preedit caret may sit inside the preedit");
    app.ime({Kind::commit, japanese});
    auto name = app.state.item().name;
    require(!name.composition && name.text == "Cube" + japanese && name.anchor == 13 && name.caret == 13 &&
                app.observed_name("hierarchy-item-cube") == "Cube" + japanese && app.feedback.empty(),
            "Commit must replace the captured range once and reach the Hierarchy");

    app.input({0us, KeyDown{Key::a, {.control = true}}});
    app.ime({Kind::start});
    app.ime({Kind::update, "x", 1});
    app.ime({Kind::cancel});
    require(app.state.item().name.text == name.text && app.state.item().name.anchor == 0 &&
                app.state.item().name.caret == 13 && !app.composing(),
            "Cancel must keep the committed bytes and selection");
    const std::string katakana = "\xe3\x83\x86\xe3\x82\xb9\xe3\x83\x88"; // katakana
    app.ime({Kind::start});
    app.ime({Kind::update, katakana, 9});
    app.ime({Kind::commit, katakana});
    require(app.state.item().name.text == katakana, "Commit must replace the selected committed text");
    name = app.state.item().name;
    app.ime({Kind::update, "late", 4});
    require(app.state.item().name == name && app.edit_diagnostics.front().code == "runtime_ime_closed" &&
                app.feedback.starts_with("Composition could not finish."),
            "Late platform steps for a closed composition must fail without editing");

    app.ime({Kind::start});
    app.ime({Kind::update, "\xe3\x81\x94", 3});
    app.input({0us, KeyDown{Key::tab}});
    require(!app.state.item().name.composition && app.state.item().name.text == katakana &&
                app.view.focused != app.view.tree->find("name"),
            "Focus traversal must cancel preedit before moving focus");
    app.ime({Kind::start});
    require(app.edit_diagnostics.front().code == "runtime_ime_target" && !app.composing(),
            "A session outside the name editor must not start");
    app.ime({Kind::update, "x", 1});
    require(app.edit_diagnostics.front().code == "runtime_ime_closed" && !app.composing() &&
                app.state.item().name.text == katakana,
            "A session outside the name editor must be ignored");
    app.focus_id("name");
    app.ime({Kind::start});
    app.ime({Kind::update, "\xe3\x81\x94", 3});
    click("hierarchy-item-sphere");
    require(app.state.selected == "sphere" && !app.state.items[1].name.composition &&
                app.state.items[1].name.text == katakana,
            "A pointer press must cancel preedit before changing selection");
    app.ime({Kind::commit, "late"});
    require(app.state.items[2].name.text == "Sphere" && app.state.items[1].name.text == katakana,
            "A stale commit must not redirect to the newly selected item");

    app.focus_id("name");
    app.input({0us, KeyDown{Key::a, {.control = true}}});
    app.input({0us, kumihimo::TextInput{std::string(max_text_edit_bytes - 3, 'x')}});
    name = app.state.item().name;
    app.ime({Kind::start});
    app.ime({Kind::commit, "\xe3\x81\x82\xe3\x82\x8a"}); // Two scalars exceed the remaining three bytes.
    require(app.state.item().name.text == name.text && !app.composing() &&
                app.edit_diagnostics.front().code == "text_too_long" &&
                app.feedback.find("4096 UTF-8 bytes") != std::string::npos,
            "A rejected commit must close preedit and retain committed bytes with feedback");
    app.input({0us, KeyDown{Key::a, {.control = true}}});
    app.input({0us, kumihimo::TextInput{"Sphere"}});
    app.ime({Kind::start});
    app.text.reject = true;
    const auto open = app.state.item().name;
    app.ime({Kind::update, "\xe3\x81\x82", 3});
    require(app.state.item().name == open && app.edit_diagnostics.front().code == "inspector_measurement",
            "Rejected preedit presentation must retain the accepted composition");
    app.text.reject = false;
    app.ime({Kind::update, "\xe3\x81\x82", 3});
    app.ime({Kind::commit, "\xe3\x81\x82"});
    require(app.state.item().name.text == "Sphere\xe3\x81\x82" && app.feedback.empty(),
            "Composition must recover after a rejected presentation");
}
void edit_rejection_smoke() {
    App app;
    app.focus_id("name");
    app.input({0us, KeyDown{Key::a, {.control = true}}});
    app.input({0us, kumihimo::TextInput{"A\xe3\x81\x82\xf0\x9f\x98\x80Z"}});
    app.input({0us, KeyDown{Key::left}});
    app.input({0us, KeyDown{Key::left, {.shift = true}}});
    app.input({0us, KeyDown{Key::left, {.shift = true}}});
    const auto accepted = app.state.items;
    const auto name = app.state.item().name;
    require(name.anchor == 8 && name.caret == 1, "Rejection fixture needs a reversed Unicode selection");
    const auto executions = app.executions;
    const auto unchanged = [&] {
        require(app.state.items == accepted && app.state.selected == "cube" && app.executions == executions &&
                    app.focused_id() == "name" && app.observed_name("hierarchy-item-cube") == name.text,
                "Rejected input must retain items, selection, focus and the accepted presentation");
    };
    for (const auto& text : {std::string("two\nlines"), std::string("two\rlines"), std::string(4097, 'x')}) {
        app.input({0us, kumihimo::TextInput{text}});
        require(!app.edit_diagnostics.empty() && app.feedback.starts_with("Name edit could not finish."),
                "Rejected committed text needs recoverable host feedback");
        unchanged();
        // The accepted state is presented again with the error notice.
        const auto& notice = app.observed("notices-feedback");
        require(app.feedback_shown() && notice.role == SemanticRole::alert && notice.name == app.feedback,
                "Rejected input must show its feedback as an alert notice");
    }
    // Feedback that cannot be presented keeps the accepted presentation; the native title shows it instead.
    const auto generation = app.view.commands.generation();
    const auto* tree = app.view.tree;
    app.text.reject = true;
    for (const auto& event : std::vector<InputEvent>{
             {0us, kumihimo::TextInput{"retry"}}, {0us, KeyDown{Key::backspace}}, {0us, KeyDown{Key::right}}}) {
        app.input(event);
        require(app.edit_diagnostics.front().code == "inspector_measurement" && !app.feedback.empty(),
                "Rejected text, deletion and selection staging must preserve the original diagnostic");
        unchanged();
        require(app.view.tree == tree && app.view.commands.generation() == generation && !app.feedback_shown(),
                "Unpresentable feedback must keep the accepted view");
    }
    app.text.reject = false;
    app.input({0us, kumihimo::TextInput{"retry"}});
    require(app.state.item().name.text == "AretryZ" && app.state.item().name.revision == name.revision + 1 &&
                app.executions == executions + 1 && app.edit_diagnostics.empty() && app.feedback.empty() &&
                app.state.notices.empty(),
            "A successful retry must replace the retained selection once and clear feedback and its notice");
    const auto cube = app.state.item();
    app.action("hierarchy-item-sphere");
    app.focus_id("name");
    app.input({0us, kumihimo::TextInput{"!"}});
    app.action("hierarchy-item-cube");
    require(app.state.item() == cube && app.state.items[2].name.text == "Sphere!",
            "Recovered editing must retain independent items across selection changes");
}

void clipboard_smoke() {
    App app;
    app.focus_id("name");
    auto shortcut = [&](Key key, Modifiers modifiers = {.control = true}, bool repeat = false) {
        app.input({0us, KeyDown{key, modifiers, repeat}});
    };
    auto edit = [&](auto operation) {
        const auto name = app.state.item().name;
        require(app.try_edit({name.owner, name.revision, operation}).status == CommandOutcomeStatus::success,
                "Clipboard fixture edit failed");
    };
    std::string clipboard;
    unsigned reads = 0, writes = 0;
    bool fail_read = false, fail_write = false;
    const std::vector<Diagnostic> unavailable{
        {"clipboard_unavailable", Severity::error, "/clipboard", "Injected failure"}};
    app.clipboard_read = [&]() -> Result<std::string> {
        ++reads;
        if (fail_read) return {std::nullopt, unavailable};
        return {clipboard, {}};
    };
    app.clipboard_write = [&](std::string_view text) {
        ++writes;
        if (fail_write) return unavailable;
        clipboard = text;
        return std::vector<Diagnostic>{};
    };
    edit(TextEditSelection{0, app.state.item().name.text.size()});
    edit(TextEditInsert{"A\xe3\x81\x82\xf0\x9f\x98\x80Z"}); // A, hiragana, emoji, Z.
    edit(TextEditSelection{8, 1});                          // Reverse selection of the two non-ASCII scalars.
    const auto selected = app.state.item().name;
    const auto generation = app.view.commands.generation(), executions = app.executions;
    shortcut(Key::c);
    require(clipboard == "\xe3\x81\x82\xf0\x9f\x98\x80" && writes == 1 && app.state.item().name == selected &&
                app.view.commands.generation() == generation && app.executions == executions,
            "Copy must preserve exact selected UTF-8 bytes and accepted state");
    fail_write = true;
    shortcut(Key::c);
    require(app.clipboard_diagnostics.front().code == "clipboard_unavailable" && app.state.item().name == selected &&
                app.executions == executions && app.feedback_shown() &&
                app.observed("notices-feedback").name == "Copy could not finish. Try again.",
            "Failed copy must retain the editor and show an error notice");
    fail_write = false;
    clipboard = "\xe6\x97\xa5\xe6\x9c\xac\xf0\x9f\x98\x80"; // Japanese plus a supplementary scalar.
    const auto before_items = app.state.items;
    shortcut(Key::v);
    const auto pasted = app.state.item().name;
    require(pasted.text == "A" + clipboard + "Z" && pasted.anchor == 11 && pasted.caret == 11 &&
                pasted.owner == selected.owner && pasted.revision == selected.revision + 1 &&
                app.executions == executions + 1 && app.clipboard_diagnostics.empty() &&
                app.observed_name("hierarchy-item-cube") == pasted.text,
            "Paste must replace the captured selection once and publish shared observations");
    auto expected_items = before_items;
    expected_items[1].name = pasted;
    require(app.state.items == expected_items, "Paste must retain other items and properties");
    app.action("hierarchy-item-sphere");
    app.action("hierarchy-item-cube");
    app.focus_id("name");
    require(app.state.item().name == pasted, "Select and return must retain pasted bytes and caret");
    shortcut(Key::c); // Empty selection does not overwrite clipboard.
    require(writes == 2, "Collapsed selection must not call the clipboard writer");
    const auto guarded_reads = reads, guarded_writes = writes;
    for (const auto key : {Key::c, Key::v}) {
        shortcut(key, {});
        shortcut(key, {.shift = true, .control = true});
        shortcut(key, {.control = true, .alt = true});
        shortcut(key, {.control = true, .super = true});
        shortcut(key, {.control = true}, true);
    }
    app.focus_id("hierarchy-item-cube");
    shortcut(Key::c);
    shortcut(Key::v);
    app.action("actions");
    shortcut(Key::v);
    app.input({0us, KeyDown{Key::escape}});
    require(reads == guarded_reads && writes == guarded_writes && app.state.item().name == pasted,
            "Clipboard shortcuts require exact modifiers, initial keydown and the focused editor outside menus");
    app.focus_id("name");
    edit(TextEditSelection{1, 11});
    const auto accepted = app.state.item();
    const auto accepted_executions = app.executions;
    // Rejections publish the accepted state again only to show their notice; they run no command.
    auto unchanged = [&] {
        require(app.state.item() == accepted && app.executions == accepted_executions,
                "Rejected paste must preserve accepted state and run no command");
    };
    for (const auto& text : std::vector<std::string>{"two\nlines", "two\rlines", std::string(4097, 'x'),
                                                     std::string("\xc0\xaf", 2), std::string("a\0b", 3)}) {
        clipboard = text;
        shortcut(Key::v);
        require(!app.clipboard_diagnostics.empty(), "Invalid clipboard text needs a diagnostic");
        unchanged();
    }
    clipboard.clear();
    shortcut(Key::v);
    require(app.clipboard_diagnostics.empty(), "Empty clipboard text is a no-op");
    unchanged();
    fail_read = true;
    shortcut(Key::v);
    require(app.clipboard_diagnostics.front().code == "clipboard_unavailable", "Read failure must be reported");
    unchanged();
    fail_read = false;
    clipboard = "retry";
    app.text.reject = true;
    shortcut(Key::v);
    require(app.clipboard_diagnostics.front().code == "inspector_measurement", "Presentation failure must be reported");
    unchanged();
    app.text.reject = false;
    shortcut(Key::v);
    require(app.state.item().name.text == "AretryZ" && app.state.item().name.revision == accepted.name.revision + 1,
            "Rejected paste must retry against the retained revision");
    app.clipboard_read = [&]() -> Result<std::string> {
        app.action("hierarchy-item-sphere");
        return {"wrong item", {}};
    };
    shortcut(Key::v);
    require(app.state.selected == "sphere" && app.state.item().name.text == "Sphere" &&
                app.clipboard_diagnostics.front().code == "stale_clipboard_target",
            "Host callbacks must never redirect paste to another selected item");
    app.focus_id("name");
    app.clipboard_read = [&]() -> Result<std::string> {
        edit(TextEditSelection{0, 0});
        return {"stale selection", {}};
    };
    shortcut(Key::v);
    require(app.state.item().name.text == "Sphere" && app.state.item().name.anchor == 0 &&
                app.clipboard_diagnostics.front().code == "stale_clipboard_target",
            "Changed revisions must reject a clipboard completion");
    app.clipboard_read = [&]() -> Result<std::string> {
        app.focus_id("enabled");
        return {"lost focus", {}};
    };
    shortcut(Key::v);
    require(app.state.item().name.text == "Sphere" &&
                app.clipboard_diagnostics.front().code == "stale_clipboard_target",
            "Focus loss must reject a clipboard completion");
    app.focus_id("name");
    app.clipboard_read = {};
    shortcut(Key::v);
    require(app.clipboard_diagnostics.front().code == "clipboard_unavailable", "Missing service must fail closed");
}

void cut_smoke() {
    App app;
    app.focus_id("name");
    auto edit = [&](auto operation) {
        const auto name = app.state.item().name;
        require(app.try_edit({name.owner, name.revision, operation}).status == CommandOutcomeStatus::success,
                "Cut fixture edit failed");
    };
    auto cut = [&](Modifiers modifiers = {.control = true}, bool repeat = false) {
        app.input({0us, KeyDown{Key::x, modifiers, repeat}});
    };
    std::string clipboard = "retained clipboard";
    unsigned writes = 0;
    bool fail_write = false;
    app.clipboard_write = [&](std::string_view text) {
        ++writes;
        if (fail_write)
            return std::vector<Diagnostic>{{"clipboard_write", Severity::error, "/clipboard", "Injected failure"}};
        clipboard = text;
        return std::vector<Diagnostic>{};
    };
    edit(TextEditSelection{0, app.state.item().name.text.size()});
    edit(TextEditInsert{"A\xe3\x81\x82\xf0\x9f\x98\x80Z"});
    edit(TextEditSelection{8, 1});
    const auto selected = app.state.item().name;
    const auto items = app.state.items;
    const auto executions = app.executions;
    auto unchanged = [&] {
        require(app.state.items == items && app.executions == executions,
                "Rejected cut must preserve accepted items and selection and run no command");
    };
    for (const auto modifiers : {Modifiers{}, Modifiers{.shift = true, .control = true},
                                 Modifiers{.control = true, .alt = true}, Modifiers{.control = true, .super = true}})
        cut(modifiers);
    cut({.control = true}, true);
    require(writes == 0, "Cut requires exact modifiers and an initial keydown");
    unchanged();
    fail_write = true;
    cut();
    require(app.clipboard_diagnostics.front().code == "clipboard_write" && clipboard == "retained clipboard",
            "Failed clipboard write must not delete the selected text");
    unchanged();
    fail_write = false;
    app.text.reject = true;
    cut();
    require(app.clipboard_diagnostics.front().code == "inspector_measurement" &&
                clipboard == "\xe3\x81\x82\xf0\x9f\x98\x80",
            "Rejected cut presentation must report failure after copying the original selection");
    unchanged();
    app.text.reject = false;
    cut();
    const auto cut_name = app.state.item().name;
    auto expected = items;
    expected[1].name = cut_name;
    require(cut_name.text == "AZ" && cut_name.owner == selected.owner && cut_name.revision == selected.revision + 1 &&
                cut_name.anchor == 1 && cut_name.caret == 1 && app.state.items == expected &&
                clipboard == "\xe3\x81\x82\xf0\x9f\x98\x80" && app.executions == executions + 1 &&
                app.clipboard_diagnostics.empty() && app.observed_name("hierarchy-item-cube") == "AZ",
            "Cut retry must erase exactly the reverse Unicode selection once through the name command");
    const auto empty_generation = app.view.commands.generation(), empty_executions = app.executions;
    cut();
    require(writes == 3 && app.state.item().name == cut_name && app.view.commands.generation() == empty_generation &&
                app.executions == empty_executions,
            "Collapsed cut must preserve the following scalar, clipboard and generation");
    app.action("hierarchy-item-sphere");
    app.action("hierarchy-item-cube");
    app.focus_id("name");
    require(app.state.item().name == cut_name, "Select and return must retain cut text and selection");
    edit(TextEditSelection{0, 2});
    app.focus_id("enabled");
    cut();
    app.focus_id("name");
    app.action("actions");
    cut();
    app.input({0us, KeyDown{Key::escape}});
    require(writes == 3 && app.state.item().name.text == "AZ", "Cut must respect focus and open menu routing");
    app.focus_id("name");
    app.clipboard_write = {};
    const auto missing = app.state.item().name;
    cut();
    require(app.state.item().name == missing && app.clipboard_diagnostics.front().code == "clipboard_unavailable",
            "Missing write service must leave cut selection intact");

    for (unsigned change = 0; change < 4; ++change) {
        App reentrant;
        reentrant.focus_id("name");
        const auto name = reentrant.state.item().name;
        require(reentrant.try_edit({name.owner, name.revision, TextEditSelection{0, name.text.size()}}).status ==
                    CommandOutcomeStatus::success,
                "Reentrant cut fixture selection failed");
        auto accepted = reentrant.state.items;
        auto accepted_executions = reentrant.executions;
        reentrant.clipboard_write = [&](std::string_view text) {
            if (change == 0)
                reentrant.action("hierarchy-item-sphere");
            else if (change == 1) {
                const auto observed = reentrant.state.item().name;
                require(reentrant.try_edit({observed.owner, observed.revision, TextEditSelection{0, 0}}).status ==
                            CommandOutcomeStatus::success,
                        "Reentrant selection edit failed");
            } else if (change == 2)
                reentrant.focus_id("enabled");
            else
                reentrant.action("actions");
            require(text == "Cube", "Cut callback must borrow captured bytes even after changing the target");
            accepted = reentrant.state.items;
            accepted_executions = reentrant.executions;
            return std::vector<Diagnostic>{};
        };
        reentrant.input({0us, KeyDown{Key::x, {.control = true}}});
        require(reentrant.state.items == accepted && reentrant.executions == accepted_executions &&
                    reentrant.clipboard_diagnostics.front().code == "stale_clipboard_target",
                "Changed item, revision, focus or menu must reject deletion after the clipboard write");
    }
}

void appearance_smoke() {
    App app;
    const auto style = [&](std::string_view id) -> const ResolvedStyle& {
        return app.view.styles[app.view.tree->find(id)->index];
    };
    const auto row = app.view.box("hierarchy-item-sphere").border_box;
    const auto sphere = app.view.center("hierarchy-item-sphere");
    const auto accepted = app.state.items;
    const auto generation = app.view.commands.generation();
    const auto* tree = app.view.tree;
    const auto normal = style("hierarchy-item-sphere").background;
    require(row.size.height >= 30 && style("name").corner_radius == 6 && style("amount-track").corner_radius == 4,
            "Inspector must use comfortable hierarchy rows and rounded controls");
    require(style("hierarchy-item-cube").background != style("hierarchy-item-sphere").background &&
                style("hierarchy-label-cube").color == Color{1, 1, 1, 1},
            "Controlled selection must have a distinct fill and inherited readable label color");
    std::vector<UiDrawList> states{app.view.paint};
    app.input({0us, PointerMove{{1}, sphere}}, CommandSource::pointer);
    states.push_back(app.view.paint);
    require(app.view.tree == tree && app.view.commands.generation() == generation && app.state.items == accepted &&
                app.state.selected == "cube" && app.executions == 0,
            "Hover feedback must retain the accepted tree, commands and item values");
    const auto hovered = style("hierarchy-item-sphere").background;
    app.input({0us, PointerDown{{1}, sphere}}, CommandSource::pointer);
    states.push_back(app.view.paint);
    require(style("hierarchy-item-sphere").background != hovered && app.state.selected == "cube",
            "Press feedback must survive focus publication without prematurely selecting");
    const auto away = app.view.center("actions");
    app.input({0us, PointerMove{{1}, away}}, CommandSource::pointer);
    require(style("hierarchy-item-sphere").background == normal, "Leaving a pressed row must remove its active fill");
    app.input({0us, PointerUp{{1}, away}}, CommandSource::pointer);
    require(app.executions == 0 && app.state.selected == "cube",
            "Releasing outside the pressed row must not select an item");
    app.input({0us, PointerDown{{1}, sphere}}, CommandSource::pointer);
    app.input({0us, PointerCancel{{1}}}, CommandSource::pointer);
    app.input({0us, PointerUp{{1}, sphere}}, CommandSource::pointer);
    require(app.executions == 0 && app.state.selected == "cube",
            "Cancelled visual presses must not activate on release");
    app.input({0us, PointerDown{{1}, sphere}}, CommandSource::pointer);
    app.input({0us, PointerUp{{1}, sphere}}, CommandSource::pointer);
    require(app.executions == 1 && app.state.selected == "sphere" && app.state.items == accepted,
            "A styled press/release must select exactly once without editing item values");
    app.input({0us, PointerMove{{1}, away}}, CommandSource::pointer);
    app.focus_id("name");
    states.push_back(app.view.paint);
    app.focus_id("hierarchy-item-sphere");
    states.push_back(app.view.paint);
    require(app.view.box("hierarchy-item-sphere").border_box == row &&
                style("hierarchy-item-sphere").border_color != Color{0, 0, 0, 0},
            "Focus must remain distinct from selection without moving hierarchy geometry");
    CpuFrameCapture frames;
    for (auto& paint : states) {
        std::erase_if(paint.commands,
                      [](const auto& command) { return std::holds_alternative<DrawGlyphRun>(command); });
        paint.commands.insert(paint.commands.begin(),
                              PushTransform{Affine2D{.tx = -row.origin.x, .ty = -row.origin.y}});
        paint.commands.push_back(PopTransform{});
    }
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        std::vector<CapturedImage> images;
        for (const auto& paint : states)
            images.push_back(take(frames.capture({0, row.size, scale, take(capture_extent(row.size, scale)), &paint})));
        for (const auto [before, after] :
             std::vector<std::pair<std::size_t, std::size_t>>{{0, 1}, {1, 2}, {0, 3}, {3, 4}}) {
            const auto& a = images[before];
            const auto& b = images[after];
            std::size_t changes = 0;
            for (unsigned y = 0; y < a.extent.height; ++y)
                for (unsigned x = 0; x < a.extent.width; ++x) {
                    const auto at = (std::size_t(y) * a.extent.width + x) * 4;
                    if (a.pixels[at] != b.pixels[at] || a.pixels[at + 1] != b.pixels[at + 1] ||
                        a.pixels[at + 2] != b.pixels[at + 2])
                        ++changes;
                }
            require(changes >= 32, "Hover, press, selection and focus must change actual row pixels at every scale");
        }
    }
    app.focus_id("amount");
    const auto track = app.view.box("amount-track").border_box;
    const auto amount = app.state.item().amount;
    app.input({0us, PointerDown{{1}, {track.origin.x + 100, track.origin.y + 6}}}, CommandSource::pointer);
    require(style("amount").background == Color{.8f, .87f, .98f, 1} && app.state.item().amount == amount,
            "A stationary Slider drag must show active feedback without changing its value");
    app.input({0us, PointerCancel{{1}}}, CommandSource::pointer);
    require(style("amount").background != Color{.8f, .87f, .98f, 1},
            "Slider cancellation must clear its active feedback");
    app.resize({492, 360 + status_bar_height});
    app.focus_id("amount");
    const auto pane = app.view.box("inspector").padding_box();
    const auto& control = app.view.box("amount").border_box;
    const auto& narrow_track = app.view.box("amount-track").border_box;
    require(narrow_track.origin.x >= pane.origin.x &&
                narrow_track.origin.x + narrow_track.size.width <= pane.origin.x + pane.size.width &&
                narrow_track.origin.x + narrow_track.size.width <= control.origin.x + control.size.width,
            "The complete Slider track must fit the 320-unit minimum Inspector pane");
    require(app.state.items == accepted && app.state.selected == "sphere",
            "Visual layout and drag feedback must preserve independent item data");
}

void gradient_card_smoke() {
    App app;
    const auto card = app.view.box("item-card").border_box;
    const auto fill =
        std::find_if(app.view.paint.commands.begin(), app.view.paint.commands.end(), [&](const DrawCommand& command) {
            const auto* rect = std::get_if<DrawRect>(&command);
            return rect && rect->rect == card && rect->gradient;
        });
    require(fill != app.view.paint.commands.end(), "Inspector card must paint a gradient through ordinary styles");
    auto rect = std::get<DrawRect>(*fill);
    const auto& gradient = std::get<RadialGradient>(*rect.gradient);
    require(gradient.stops.size() == 3 && gradient.stops[1].offset == .42f,
            "Inspector card must retain its authored nonuniform interior stop");
    rect.rect.origin = {};
    CpuFrameCapture frames;
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        UiDrawList paint{{rect}};
        const auto image = take(frames.capture({0, card.size, scale, take(capture_extent(card.size, scale)), &paint}));
        require(image.pixels[3] == 0, "Inspector gradient must retain transparent rounded corners");
        const auto y = image.extent.height / 2;
        const auto left = (std::size_t(y) * image.extent.width + image.extent.width / 4) * 4;
        const auto right = (std::size_t(y) * image.extent.width + image.extent.width * 3 / 4) * 4;
        require(image.pixels[left] < image.pixels[right] && image.pixels[left + 3] == 255 &&
                    image.pixels[right + 3] == 255,
                "Inspector gradient must visibly change color across the card at every scale");
        auto shorthand = rect;
        auto& two = std::get<RadialGradient>(*shorthand.gradient);
        two.start_color = gradient.stops.front().color;
        two.end_color = gradient.stops.back().color;
        two.stops.clear();
        const UiDrawList two_colors{{shorthand}};
        const auto two_color_image =
            take(frames.capture({0, card.size, scale, take(capture_extent(card.size, scale)), &two_colors}));
        require(image != two_color_image, "Inspector's interior stop must change actual pixels, not only style data");
        auto linear = rect;
        linear.gradient = LinearGradient{.start = {0, 0}, .end = {1, 1}, .stops = gradient.stops};
        const UiDrawList linear_paint{{linear}};
        const auto linear_image =
            take(frames.capture({0, card.size, scale, take(capture_extent(card.size, scale)), &linear_paint}));
        require(image != linear_image, "Inspector must render a radial highlight rather than a linear substitute");
    }
}

// Brushed metal's chip paints its conic sheen through ordinary styles: light where the sweep reaches a light
// stop, darker an eighth of a turn later, with transparent rounded corners, and brighter on hover.
void metal_sheen_smoke() {
    App app;
    app.action("sections-tab-display");
    // Tall enough that the chips sit inside the Inspector's scroll viewport, where the pointer reaches them.
    app.resize({default_viewport.width, 720});
    const auto sheen = [&] {
        const auto chip = app.view.box("material-chip-brushed_metal").border_box;
        const auto fill = std::find_if(app.view.paint.commands.begin(), app.view.paint.commands.end(),
                                       [&](const DrawCommand& command) {
                                           const auto* rect = std::get_if<DrawRect>(&command);
                                           return rect && rect->rect == chip && rect->gradient;
                                       });
        require(fill != app.view.paint.commands.end(), "Brushed metal's chip must paint its sheen");
        return std::get<DrawRect>(*fill);
    };
    auto rect = sheen();
    const auto conic = std::get<ConicGradient>(*rect.gradient);
    require(conic.start_angle == 20 && conic.stops.size() == 9 && conic.stops.front().color == conic.stops.back().color,
            "The sheen must sweep from 20 degrees and end on the color it starts with");
    require(std::get<ConicGradient>(*sheen().gradient) == conic, "Repainting must keep the sheen");
    const auto size = rect.rect.size;
    rect.rect.origin = {};
    CpuFrameCapture frames;
    // Directions from the center at whole and odd eighths of a turn after the start angle, 8 units out.
    const auto at = [&](const CapturedImage& image, float scale, double degrees) {
        const double radians = degrees * std::numbers::pi / 180;
        const auto x = static_cast<std::size_t>((size.width / 2 + 8 * std::sin(radians)) * scale);
        const auto y = static_cast<std::size_t>((size.height / 2 - 8 * std::cos(radians)) * scale);
        return image.pixels[(y * image.extent.width + x) * 4];
    };
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        const UiDrawList paint{{rect}};
        const auto image = take(frames.capture({0, size, scale, take(capture_extent(size, scale)), &paint}));
        require(image.pixels[3] == 0, "The sheen must keep the chip's transparent rounded corners");
        require(at(image, scale, 20) > at(image, scale, 65) + 20 && at(image, scale, 110) > at(image, scale, 65) + 20,
                "The sheen must turn from light to dark and back around the chip's center at every scale");
        auto linear = rect;
        linear.gradient = LinearGradient{.start = {0, .5f}, .end = {1, .5f}, .stops = conic.stops};
        const UiDrawList linear_paint{{linear}};
        require(image != take(frames.capture({0, size, scale, take(capture_extent(size, scale)), &linear_paint})),
                "The sheen must sweep around its center rather than across the chip");
    }
    app.input({0us, PointerMove{{1}, app.view.center("material-chip-brushed_metal")}}, CommandSource::pointer);
    const auto hovered = std::get<ConicGradient>(*sheen().gradient);
    require(hovered.start_angle == conic.start_angle && hovered.stops[0].color.b > conic.stops[0].color.b &&
                hovered.stops[1].color.b > conic.stops[1].color.b,
            "Hover must brighten the sheen without turning it");
}

void analytic_fill_smoke() {
    App app;
    const auto box = app.view.box("enabled-indicator").border_box;
    const auto style = app.view.styles[app.view.tree->find("enabled-indicator")->index];
    require(style.background_shape == FillShape::ellipse && style.background_antialias && box.size == Size{8, 8},
            "Enabled indicator must resolve an ordinary smooth circular background");
    CpuFrameCapture frames;
    auto smooth_paint = app.view.paint;
    std::erase_if(smooth_paint.commands,
                  [](const auto& command) { return std::holds_alternative<DrawGlyphRun>(command); });
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        auto hard_paint = smooth_paint;
        for (auto& command : hard_paint.commands)
            if (auto* fill = std::get_if<DrawRect>(&command)) fill->antialias = false;
        const auto extent = take(capture_extent(app.viewport, scale));
        const auto actual = take(frames.capture({0, app.viewport, scale, extent, &smooth_paint}));
        const auto hard = take(frames.capture({0, app.viewport, scale, extent, &hard_paint}));
        require(actual != hard, "Inspector analytic coverage must change actual decoration pixels at every scale");
    }
    const auto enabled = app.state.item().enabled;
    app.action("enabled");
    require(app.view.box("enabled-indicator").border_box == box &&
                app.view.styles[app.view.tree->find("enabled-indicator")->index].background != style.background &&
                app.state.item().enabled != enabled,
            "Enabled indicator must follow accepted edits without changing layout");
}

void shadow_card_smoke() {
    App app;
    // Leave room below the card, which now includes the Scale input, Visibility choices, Notes and the bordered
    // Purpose field.
    app.resize({960, 712 + status_bar_height});
    const auto& box = app.view.box("item-card");
    const auto fill =
        std::find_if(app.view.paint.commands.begin(), app.view.paint.commands.end(), [&](const auto& command) {
            const auto* rect = std::get_if<DrawRect>(&command);
            return rect && rect->rect == box.border_box && rect->gradient;
        });
    require(fill != app.view.paint.commands.end() && fill != app.view.paint.commands.begin() &&
                std::holds_alternative<DrawShadow>(*(fill - 1)),
            "Inspector card must paint its shadow immediately before its ordinary gradient");
    const auto shadow = std::get<DrawShadow>(*(fill - 1));
    require(shadow.rect == Rect{{box.border_box.origin.x, box.border_box.origin.y + 4}, box.border_box.size} &&
                shadow.softness == 8 && shadow.corner_radius == 12 && shadow.color.a == .18f,
            "Inspector must retain the authored shadow geometry and opacity");
    CpuFrameCapture frames;
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        UiDrawList plain{{DrawRect{{{}, app.viewport}, {.95f, .95f, .98f, 1}}}};
        if (box.clip) plain.commands.push_back(PushClip{*box.clip});
        auto decorated = plain;
        decorated.commands.push_back(shadow);
        plain.commands.push_back(*fill);
        decorated.commands.push_back(*fill);
        if (box.clip) {
            plain.commands.push_back(PopClip{});
            decorated.commands.push_back(PopClip{});
        }
        const auto extent = take(capture_extent(app.viewport, scale));
        const auto baseline = take(frames.capture({0, app.viewport, scale, extent, &plain}));
        const auto actual = take(frames.capture({0, app.viewport, scale, extent, &decorated}));
        std::size_t outside_changes = 0;
        for (unsigned y = 0; y < extent.height; ++y)
            for (unsigned x = 0; x < extent.width; ++x) {
                const auto at = (std::size_t(y) * extent.width + x) * 4;
                const double lx = (x + .5) / scale, ly = (y + .5) / scale;
                if (ly >= box.border_box.origin.y + box.border_box.size.height &&
                    actual.pixels[at] != baseline.pixels[at])
                    ++outside_changes;
                if (lx > box.border_box.origin.x + 12 &&
                    lx < box.border_box.origin.x + box.border_box.size.width - 12 &&
                    ly > box.border_box.origin.y + 12 && ly < box.border_box.origin.y + box.border_box.size.height - 12)
                    require(actual.pixels[at] == baseline.pixels[at],
                            "Opaque card fill must retain its pixels above the shadow");
            }
        require(outside_changes >= 16,
                "Inspector shadow must visibly darken actual pixels below the card at every scale");
    }
}

void inset_name_smoke() {
    App app;
    const auto box = app.view.box("name");
    const auto shadow_at =
        std::find_if(app.view.paint.commands.begin(), app.view.paint.commands.end(), [&](const auto& command) {
            const auto* shadow = std::get_if<DrawShadow>(&command);
            return shadow && shadow->inset && shadow->rect == box.border_box;
        });
    require(shadow_at != app.view.paint.commands.end() && shadow_at != app.view.paint.commands.begin() &&
                shadow_at + 1 != app.view.paint.commands.end() && std::holds_alternative<DrawRect>(*(shadow_at - 1)) &&
                std::holds_alternative<DrawBorder>(*(shadow_at + 1)),
            "Inspector name inset must paint between its fill and inside border");
    auto shadow = std::get<DrawShadow>(*shadow_at);
    auto fill = std::get<DrawRect>(*(shadow_at - 1));
    auto border = std::get<DrawBorder>(*(shadow_at + 1));
    require(shadow.softness == 4 && shadow.offset == Point{0, 1} && shadow.corner_radius == 6 && shadow.color.a == .2f,
            "Inspector name must retain its authored inset softness, direction, radius and alpha");
    shadow.rect.origin = fill.rect.origin = border.rect.origin = {4, 4};
    const Size viewport{shadow.rect.size.width + 8, shadow.rect.size.height + 8};
    const UiDrawList plain{{DrawRect{{{}, viewport}, {1, 1, 1, 1}}, fill, border}};
    const UiDrawList decorated{{DrawRect{{{}, viewport}, {1, 1, 1, 1}}, fill, shadow, border}};
    CpuFrameCapture frames;
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        const auto extent = take(capture_extent(viewport, scale));
        const auto baseline = take(frames.capture({0, viewport, scale, extent, &plain}));
        const auto actual = take(frames.capture({0, viewport, scale, extent, &decorated}));
        std::size_t darkened = 0;
        for (unsigned y = 0; y < extent.height; ++y)
            for (unsigned x = 0; x < extent.width; ++x) {
                const auto at = (std::size_t(y) * extent.width + x) * 4;
                const double lx = (x + .5) / scale - 4, ly = (y + .5) / scale - 4;
                if (actual.pixels[at] < baseline.pixels[at]) ++darkened;
                if (lx < 0 || ly < 0 || lx >= shadow.rect.size.width || ly >= shadow.rect.size.height ||
                    (lx > 8 && ly > 8 && lx < shadow.rect.size.width - 8 && ly < shadow.rect.size.height - 8))
                    require(actual.pixels[at] == baseline.pixels[at],
                            "Name inset must preserve outside pixels and the readable center");
            }
        require(darkened >= 16, "Name inset must visibly darken actual interior pixels at every scale");
    }
    const auto accepted = app.state.items;
    app.focus_id("name");
    app.input({0us, PointerMove{{1}, app.view.center("name")}}, CommandSource::pointer);
    require(app.view.styles[app.view.tree->find("name")->index].box_shadow ==
                    BoxShadow{{0, 1}, 4, {.18f, .22f, .38f, .2f}, true} &&
                app.state.items == accepted && app.view.box("name").border_box == box.border_box,
            "Focus and hover must retain the inset, editing data and name geometry");
}

void outline_smoke() {
    App app;
    const auto items = app.state.items;
    for (const auto* id : {"name", "hierarchy-item-sphere"}) {
        const auto box = app.view.box(id).border_box;
        app.focus_id(id);
        require(app.view.box(id).border_box == box && app.state.items == items,
                "Focus outlines must preserve editing data and layout geometry");
        const auto& style = app.view.styles[app.view.tree->find(id)->index];
        require(style.outline && style.outline->width == 1.5f && style.outline->offset == 1,
                "Inspector focus must resolve an ordinary outside outline");
        const bool dashed = std::string_view(id).starts_with("hierarchy");
        require(style.outline->dash_length == (dashed ? 4.f : 0.f) && style.outline->gap_length == (dashed ? 2.f : 0.f),
                "Hierarchy focus must use a continuous rounded dash pattern distinct from control focus");
        const auto found =
            std::find_if(app.view.paint.commands.begin(), app.view.paint.commands.end(), [&](const auto& command) {
                const auto* stroke = std::get_if<DrawStroke>(&command);
                return stroke && stroke->rect.origin == Point{box.origin.x - 2.5f, box.origin.y - 2.5f};
            });
        require(found != app.view.paint.commands.end(), "Inspector focus must emit the smooth stroke command");
        auto stroke = std::get<DrawStroke>(*found);
        require(stroke.around && stroke.around->box == box && stroke.around->offset == 1,
                "Inspector focus must keep its distance to the focused box");
        stroke.rect.origin = {4, 4};
        stroke.around->box.origin = {6.5f, 6.5f};
        const Size viewport{stroke.rect.size.width + 8, stroke.rect.size.height + 8};
        const UiDrawList paint{{stroke}};
        CpuFrameCapture frames;
        for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
            const auto extent = take(capture_extent(viewport, scale));
            const auto image = take(frames.capture({0, viewport, scale, extent, &paint}));
            std::size_t partial = 0, opaque = 0;
            for (std::size_t at = 3; at < image.pixels.size(); at += 4) {
                partial += image.pixels[at] > 0 && image.pixels[at] < 255;
                opaque += image.pixels[at] == 255;
            }
            require(partial >= 16 && opaque >= 16,
                    "Inspector focus must have actual smooth edge pixels and visible interiors at every scale");
        }
        app.focus_id("actions");
        require(!app.view.styles[app.view.tree->find(id)->index].outline && app.state.items == items,
                "Moving focus must remove the previous outline without changing item data");
    }
}

void visibility_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto semantics = [&] { return app.view.inspection.semantics.nodes; };
    const auto entry = [&](std::string_view id) {
        const auto nodes = semantics();
        const auto found =
            std::find_if(nodes.begin(), nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
        require(found != nodes.end(), "Visibility observation is missing");
        return *found;
    };
    app.action("sections-tab-display");
    const auto group = entry("visibility");
    const auto inherited = entry("visibility-option-inherited");
    require(group.role == SemanticRole::radio_group && group.name == "Visibility" &&
                inherited.role == SemanticRole::radio && inherited.name == "Inherited" && inherited.selected == true &&
                entry("visibility-option-hidden").selected == false,
            "Visibility must expose a named radio group with the accepted choice checked");
    app.focus_id("sections-tab-display");
    input(KeyDown{Key::tab});
    require(app.view.focused == app.view.tree->find("visibility-option-inherited"),
            "Tab must enter Visibility at the checked option");
    const auto executions = app.executions;
    input(KeyDown{Key::down});
    require(app.state.item().visibility == "visible" && app.executions == executions + 1 &&
                app.view.focused == app.view.tree->find("visibility-option-visible") &&
                entry("visibility-option-visible").selected == true &&
                entry("visibility-option-inherited").selected == false,
            "An arrow must move focus and select through one ordinary command");
    input(KeyDown{Key::up});
    input(KeyDown{Key::up});
    require(app.state.item().visibility == "hidden", "Arrows must wrap through the options");
    input(KeyDown{Key::tab, {.shift = true}});
    require(app.view.focused == app.view.tree->find("sections-tab-display") && app.state.item().visibility == "hidden",
            "Shift+Tab must leave the group without changing the choice");
    const auto point = app.view.reachable("visibility-option-visible");
    input(PointerDown{{1}, point}, CommandSource::pointer);
    input(PointerUp{{1}, point}, CommandSource::pointer);
    require(app.state.item().visibility == "visible" &&
                app.view.focused == app.view.tree->find("visibility-option-visible"),
            "A pointer press must focus and select an option");
    const auto label = [&](std::string_view key) {
        return app.view.styles[app.view.tree->find("visibility-label-" + std::string(key))->index].color;
    };
    require(label("visible") != label("hidden"), "The checked option label must be emphasized");
    app.action("hierarchy-item-sphere");
    require(app.state.item().visibility == "inherited" && entry("visibility-option-inherited").selected == true,
            "Another item must show its own visibility");
    app.action("visibility-option-hidden");
    app.action("hierarchy-item-cube");
    require(app.state.item().visibility == "visible", "Returning to an item must retain its visibility");
    app.action("hierarchy-item-sphere");
    require(app.state.item().visibility == "hidden", "Each item must retain an independent visibility");

    // The group is a wrapping row: one line in the wide pane, inside the narrow control column at 492 units.
    const auto option = [&](std::string_view key) {
        return app.view.box("visibility-option-" + std::string(key)).border_box;
    };
    const auto right = [](const Rect& rect) { return rect.origin.x + rect.size.width; };
    const auto bottom = [](const Rect& rect) { return rect.origin.y + rect.size.height; };
    require(option("visible").origin.y == option("inherited").origin.y &&
                option("hidden").origin.y == option("inherited").origin.y &&
                option("visible").origin.x == right(option("inherited")) + 4 &&
                option("hidden").origin.x == right(option("visible")) + 4,
            "Visibility choices must share one line in the wide Inspector");
    app.action("hierarchy-item-cube");
    app.resize({492, 360 + status_bar_height});
    const auto lines = app.view.box("visibility").content_box();
    const auto shadows = app.view.box("shadows").border_box;
    require(option("inherited").origin.x == lines.origin.x && right(option("inherited")) <= right(lines) &&
                right(option("visible")) <= right(lines) && right(option("hidden")) <= right(lines) &&
                bottom(option("hidden")) == bottom(lines) && shadows.origin.y >= bottom(lines) + 12,
            "Narrow Visibility choices must stay inside the control column and push Shadows below their lines");
    const auto choice = app.view.reachable("visibility-option-hidden");
    input(PointerDown{{1}, choice}, CommandSource::pointer);
    input(PointerUp{{1}, choice}, CommandSource::pointer);
    require(app.state.item().visibility == "hidden" &&
                app.view.focused == app.view.tree->find("visibility-option-hidden"),
            "A pointer press on a choice in the narrow column must focus and select it");
    app.focus_id("visibility-option-inherited");
    input(KeyDown{Key::down});
    require(app.state.item().visibility == "visible", "Arrow order must stay in declared order across lines");
}
void shadows_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    app.action("sections-tab-display");
    const auto& on = app.observed("shadows");
    require(on.role == SemanticRole::switch_ && on.name == "Cast shadows" && on.selected == true &&
                on.actions == std::vector<SemanticAction>{{"activate", "item.shadows"}},
            "Shadows must expose a named switch with the accepted on state");
    const auto track = app.view.box("shadows-track").border_box;
    const auto on_thumb = app.view.box("shadows-thumb").border_box;
    const auto on_color = app.view.styles[app.view.tree->find("shadows-track")->index].background;
    app.focus_id("visibility-option-inherited");
    input(KeyDown{Key::tab});
    require(app.view.focused == app.view.tree->find("shadows"), "Tab must reach the switch after Visibility");
    const auto executions = app.executions;
    input(Activate{});
    require(!app.state.item().shadows && app.executions == executions + 1 && app.observed_checked("shadows") == false,
            "Activate must toggle the switch through one ordinary command");
    // Focus reveal may scroll the card, so compare the thumb with its own track.
    const auto off_track = app.view.box("shadows-track").border_box;
    const auto off_thumb = app.view.box("shadows-thumb").border_box;
    require(off_track.size == track.size && off_thumb.origin.x - off_track.origin.x == 3 &&
                on_thumb.origin.x - track.origin.x == track.size.width - 3 - on_thumb.size.width &&
                off_thumb.origin.y - off_track.origin.y == on_thumb.origin.y - track.origin.y &&
                app.view.styles[app.view.tree->find("shadows-track")->index].background != on_color,
            "An off switch must move its thumb to the start and change its track color without resizing the track");
    input(Navigate{Direction::right});
    require(!app.state.item().shadows, "Arrows must not toggle the switch");
    const auto point = app.view.reachable("shadows-track");
    input(PointerDown{{1}, point}, CommandSource::pointer);
    input(PointerUp{{1}, point}, CommandSource::pointer);
    require(app.state.item().shadows && app.observed_checked("shadows") == true,
            "A pointer press on the track must toggle the switch");
    app.action("shadows");
    app.action("hierarchy-item-sphere");
    require(app.state.item().shadows && app.observed_checked("shadows") == true,
            "Another item must show its own shadows value");
    app.action("hierarchy-item-cube");
    require(!app.state.item().shadows, "Returning to an item must retain its shadows value");
}
void purpose_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    app.action("sections-tab-display");
    const auto trigger = app.observed("purpose");
    require(trigger.role == SemanticRole::combobox && trigger.name == "Purpose" && trigger.value == "Default" &&
                trigger.expanded == false &&
                trigger.actions == std::vector<SemanticAction>{{"activate", "purpose.toggle"}},
            "Purpose must expose a named combobox with the accepted value");
    const auto list_node = app.view.tree->find("purpose-list");
    require(list_node && std::none_of(app.view.layout->boxes.begin(), app.view.layout->boxes.end(),
                                      [&](const LayoutBox& box) { return box.node == *list_node; }),
            "A closed Purpose list must not be shown");
    app.focus_id("shadows");
    input(KeyDown{Key::tab});
    require(app.focused_on("purpose"), "Tab must reach Purpose after Cast shadows");
    auto executions = app.executions;
    input(KeyDown{Key::down});
    require(app.state.menu == OpenMenu::none && app.executions == executions && app.state.item().purpose == "default",
            "Plain Down must not open or change Purpose");
    app.focus_id("purpose");
    input(KeyDown{Key::down, {.alt = true}});
    require(app.state.menu == OpenMenu::purpose && app.executions == executions + 1 &&
                app.focused_on("purpose-option-default") && app.observed("purpose").expanded == true &&
                app.observed("purpose-list").role == SemanticRole::listbox &&
                app.observed("purpose-option-default").selected == true,
            "Alt+Down must open the list at the selected option");
    const auto field = app.view.box("purpose").border_box;
    const auto list = app.view.box("purpose-list").border_box;
    require(
        list.size.width >= field.size.width && list.origin.x == field.origin.x &&
            (list.origin.y >= field.origin.y + field.size.height || list.origin.y + list.size.height <= field.origin.y),
        "The Purpose list must sit beside the trigger and be at least as wide");
    input(KeyDown{Key::down});
    input(KeyDown{Key::down});
    require(app.focused_on("purpose-option-proxy") && app.state.item().purpose == "default" &&
                app.executions == executions + 1,
            "Arrows must move within the list without selecting");
    input(Activate{});
    require(app.state.item().purpose == "proxy" && app.state.menu == OpenMenu::none && app.focused_on("purpose") &&
                app.observed_value("purpose") == "Proxy" && app.view.tree->find("modified-badge") &&
                app.executions == executions + 2,
            "Activate must choose the focused option, close the list and return focus");
    input(Activate{});
    require(app.state.menu == OpenMenu::purpose && app.focused_on("purpose-option-proxy"),
            "Activating the trigger must open the list at the new selection");
    input(KeyDown{Key::up});
    input(KeyDown{Key::escape});
    require(app.state.item().purpose == "proxy" && app.state.menu == OpenMenu::none && app.focused_on("purpose"),
            "Escape must dismiss without choosing");
    input(Activate{});
    input(KeyDown{Key::tab});
    require(app.state.menu == OpenMenu::none && app.state.item().purpose == "proxy" && !app.focused_on("purpose") &&
                !app.focused_on("purpose-option-proxy"),
            "Tab must close the list and continue from the trigger");
    const auto press = [&](std::string_view id) {
        const auto point = app.view.reachable(id);
        input(PointerDown{{1}, point}, CommandSource::pointer);
        input(PointerUp{{1}, point}, CommandSource::pointer);
    };
    press("purpose");
    require(app.state.menu == OpenMenu::purpose, "A press on the trigger must open the list");
    input(PointerMove{{1}, app.view.reachable("purpose-option-guide")}, CommandSource::pointer);
    require(app.focused_on("purpose-option-guide"), "Hover must focus an option");
    const auto before = app.view.box("purpose").border_box;
    press("purpose-option-guide");
    require(app.state.item().purpose == "guide" && app.state.menu == OpenMenu::none && app.focused_on("purpose") &&
                app.view.box("purpose").border_box == before,
            "A pointer press must choose an option, close the list and keep the trigger where it was");
    press("purpose");
    executions = app.executions;
    press("hierarchy-item-sphere");
    // Closing runs the trigger's own toggle command, and nothing under the press.
    require(app.state.menu == OpenMenu::none && app.state.item().purpose == "guide" &&
                app.executions == executions + 1 && app.state.selected == "cube" && app.focused_on("purpose"),
            "An outside press must close the list without clicking through");
    const auto label = [&](std::string_view key) {
        return app.view.styles[app.view.tree->find("purpose-label-" + std::string(key))->index].color;
    };
    press("purpose");
    require(label("guide") != label("default"), "The selected option label must be emphasized");
    input(KeyDown{Key::escape});
    app.action("hierarchy-item-sphere");
    require(app.state.item().purpose == "default" && app.observed_value("purpose") == "Default",
            "Another item must show its own Purpose");
    app.action("hierarchy-item-cube");
    require(app.state.item().purpose == "guide", "Returning to an item must retain its Purpose");
    app.action("tool-reset");
    require(app.state.item().purpose == "default", "Reset must restore Purpose");
}
void material_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto shown = [&](std::string_view id) {
        const auto node = app.view.tree->find(id);
        return node && std::any_of(app.view.layout->boxes.begin(), app.view.layout->boxes.end(),
                                   [&](const LayoutBox& box) { return box.node == *node && box.visible; });
    };
    using Keys = std::vector<std::string>;
    const auto options = [&] {
        Keys keys;
        for (const auto& entry : app.view.inspection.semantics.nodes)
            if (entry.role == SemanticRole::option && entry.id && entry.id->starts_with("material-option-"))
                keys.push_back(entry.id->substr(16));
        return keys;
    };
    const auto active = [&]() -> std::optional<std::string> {
        for (const auto& entry : app.view.inspection.semantics.nodes)
            if (entry.role == SemanticRole::option && entry.selected == true && entry.id &&
                entry.id->starts_with("material-option-"))
                return entry.id->substr(16);
        return std::nullopt;
    };
    app.action("sections-tab-display");
    const auto field = app.observed("material");
    require(field.role == SemanticRole::combobox && field.name == "Material" && field.value == "None" &&
                field.expanded == false &&
                field.actions ==
                    std::vector<SemanticAction>{{"activate", "material.search"}, {"expand", "material.toggle"}},
            "Material must expose a named editable combobox showing the accepted material");
    require(!shown("material-list"), "A closed Material list must not be shown");
    app.focus_id("display-color");
    input(KeyDown{Key::tab});
    require(app.focused_on("material"), "Tab must reach Material after Display color");
    require(app.state.material_query.anchor == 0 && app.state.material_query.caret == 4,
            "The closed field selects the material so typing replaces it");
    auto executions = app.executions;
    input(KeyDown{Key::down});
    require(app.state.menu == OpenMenu::material && app.executions == executions + 1 && app.focused_on("material") &&
                app.observed("material").expanded == true && options().size() == material_choices.size() &&
                active() == "none",
            "Down must open every material at the accepted one and keep focus in the field");
    const auto box = app.view.box("material").border_box;
    const auto list = app.view.box("material-list").border_box;
    require(list.size.width >= box.size.width && list.origin.x == box.origin.x &&
                (list.origin.y >= box.origin.y + box.size.height || list.origin.y + list.size.height <= box.origin.y),
            "The Material list must sit beside the field and be at least as wide");
    input(KeyDown{Key::escape});
    require(app.state.menu == OpenMenu::none && app.focused_on("material") && app.state.item().material == "none",
            "Escape must close the list without choosing");

    executions = app.executions;
    input(kumihimo::TextInput{"metal"});
    require(app.state.menu == OpenMenu::material && options() == Keys{"brushed_metal", "painted_metal"} &&
                active() == "brushed_metal" && app.observed_value("material") == "metal" &&
                app.state.item().material == "none" && !app.state.history.can_undo(),
            "Typing must replace the shown material, open the list at the first match and record nothing");
    input(KeyDown{Key::down});
    require(active() == "painted_metal" && app.state.item().material == "none" && app.focused_on("material"),
            "Down must move the active match without choosing");
    input(KeyDown{Key::down});
    require(active() == "painted_metal", "Down must stop at the last match");
    input(KeyDown{Key::enter});
    require(app.state.item().material == "painted_metal" && app.state.menu == OpenMenu::none &&
                app.focused_on("material") && app.observed_value("material") == "Painted metal" &&
                app.view.tree->find("modified-badge") && app.state.history.can_undo(),
            "Enter must choose the active match, close the list and show the chosen material");
    input(KeyDown{Key::down, {.alt = true}});
    require(app.state.menu == OpenMenu::material && active() == "painted_metal" &&
                options().size() == material_choices.size(),
            "Alt+Down must reopen every material at the chosen one");
    input(KeyDown{Key::backspace});
    input(kumihimo::TextInput{"zz"});
    require(options().empty() && shown("material-empty") && !active(), "A query without matches shows the empty text");
    input(KeyDown{Key::enter});
    require(app.state.menu == OpenMenu::material && app.state.item().material == "painted_metal",
            "Enter without a match must choose nothing");
    input(KeyDown{Key::tab});
    require(app.state.menu == OpenMenu::none && !app.focused_on("material") &&
                app.state.item().material == "painted_metal" && app.observed_value("material") == "Painted metal",
            "Tab must close the list, restore the shown material and continue from the field");

    const auto press = [&](std::string_view id) {
        const auto point = app.view.reachable(id);
        input(PointerDown{{1}, point}, CommandSource::pointer);
        input(PointerUp{{1}, point}, CommandSource::pointer);
    };
    press("material-arrow");
    require(app.state.menu == OpenMenu::material && app.focused_on("material"),
            "A press on the arrow must open the list and focus the field");
    input(PointerMove{{1}, app.view.reachable("material-option-glass")}, CommandSource::pointer);
    require(active() == "glass" && app.focused_on("material"), "Hover must make a material active");
    press("material-option-glass");
    require(app.state.item().material == "glass" && app.state.menu == OpenMenu::none && app.focused_on("material") &&
                app.observed_value("material") == "Glass",
            "A press on a material must choose it and close the list");
    press("material-arrow");
    press("material-arrow");
    require(app.state.menu == OpenMenu::none, "A second press on the arrow must close the list");
    press("material-value");
    require(app.state.menu == OpenMenu::none && app.focused_on("material"),
            "A press on the query must place the caret without opening");
    press("material-arrow");
    executions = app.executions;
    press("hierarchy-item-sphere");
    require(app.state.menu == OpenMenu::none && app.state.item().material == "glass" &&
                app.executions == executions + 1 && app.state.selected == "cube",
            "An outside press must close the list through its toggle command without clicking through");
    const auto label = [&](std::string_view key) {
        return app.view.styles[app.view.tree->find("material-label-" + std::string(key))->index].color;
    };
    press("material-arrow");
    require(label("glass") != label("none"), "The chosen material label must be emphasized");
    input(KeyDown{Key::escape});

    // IME composition stays in the field while its list is open.
    app.focus_id("material");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"g"});
    app.ime({ImeStep::Kind::start});
    app.ime({ImeStep::Kind::update, "\xe3\x81\x8b", 3});
    require(app.state.menu == OpenMenu::material && app.observed_value("material") == "g\xe3\x81\x8b",
            "Composition must present its preedit in the open field");
    app.ime({ImeStep::Kind::commit, "l"});
    require(app.state.material_query.text == "gl" && options() == Keys{"glass"},
            "A committed composition must filter the materials");
    input(KeyDown{Key::escape});
    require(app.observed_value("material") == "Glass", "Closing must restore the chosen material");

    // Agents open the list and choose through the same semantic actions.
    executions = app.executions;
    app.operate(take(request_semantic_action(app.view.semantic(), *app.view.tree->find("material"), "expand")),
                CommandSource::keyboard);
    require(app.state.menu == OpenMenu::material && app.executions == executions + 1,
            "The expand action must open the list");
    app.action("material-option-wood");
    require(app.state.item().material == "wood" && app.state.menu == OpenMenu::none,
            "Activating an option must choose it");
    app.action("tool-undo");
    require(app.state.item().material == "glass" && app.observed_value("material") == "Glass",
            "Undo must restore the material and the shown query");
    app.action("hierarchy-item-sphere");
    require(app.state.item().material == "none" && app.observed_value("material") == "None",
            "Another item must show its own material");
    app.action("hierarchy-item-cube");
    require(app.state.item().material == "glass", "Returning to an item must retain its material");
    app.action("tool-reset");
    require(app.state.item().material == "none" && app.observed_value("material") == "None",
            "Reset must restore the material");

    // The swatch chips repeat as many columns as the panel's width allows and reflow as it narrows.
    const auto columns = [&] {
        std::set<float> lefts;
        for (const auto& choice : material_choices)
            lefts.insert(app.view.box("material-chip-" + choice.key).border_box.origin.x);
        return lefts.size();
    };
    // As many 112-unit columns and 4-unit gaps as the Grid's width holds.
    const auto fit = [&] {
        return static_cast<std::size_t>((app.view.box("material-swatches").border_box.size.width + 4) / (112 + 4));
    };
    const auto wide = columns();
    const auto chip = app.view.box("material-chip-none").border_box.size.width;
    require(wide >= 3 && chip >= 112 && wide == fit(), "The chips must fill as many 112-unit columns as fit");
    app.resize({492, default_viewport.height});
    const auto narrow = columns();
    require(narrow >= 1 && narrow < wide && narrow == fit() &&
                app.view.box("material-chip-none").border_box.size.width >= 112,
            "A narrower panel must reflow the chips into fewer columns");
    app.resize(default_viewport);
    require(columns() > narrow && columns() == fit(), "Widening the panel must reflow the chips into more columns");
    executions = app.executions;
    app.action("material-chip-brick");
    require(app.state.item().material == "brick" && app.executions == executions + 1 &&
                app.observed_value("material") == "Brick",
            "A chip must choose its material through the material command");
    app.action("tool-undo");
    require(app.state.item().material == "none", "Undo must restore the material a chip chose");

    // The chosen chip spans two columns. Choosing one that would start at a row's last column moves it to the
    // next row, and dense placement backfills that column with the chip after it.
    const auto chip_box = [&](std::size_t i) {
        return app.view.box("material-chip-" + material_choices[i].key).border_box;
    };
    const auto one = chip_box(1).size.width;
    std::size_t ending = fit() - 1;
    while (ending + 1 >= material_choices.size()) ending -= fit();
    app.action("material-chip-" + material_choices[ending].key);
    require(std::abs(chip_box(ending).size.width - (2 * one + 4)) < 1e-3f &&
                chip_box(ending).origin.y > chip_box(ending - 1).origin.y &&
                chip_box(ending).origin.x == chip_box(0).origin.x,
            "The chosen chip must span two columns, starting the next row when it does not fit");
    require(chip_box(ending + 1).origin.y == chip_box(ending - 1).origin.y &&
                chip_box(ending + 1).origin.x > chip_box(ending - 1).origin.x,
            "Dense placement must backfill the row end the chosen chip left");
    app.action("tool-undo");
    require(chip_box(ending).size.width == one, "Undo must return the chip to one column");
}
void texture_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto status = [&] {
        return app.view.tree->find("texture-status") ? app.text_of("texture-status") : std::string();
    };
    const auto replace = [&](std::string text) {
        input(KeyDown{Key::a, {.control = true}});
        input(kumihimo::TextInput{std::move(text)});
    };
    // The window-free host's chooser: it records each request and answers with `answer`, nullopt for Cancel.
    std::vector<ui::FileDialogRequest> requests;
    std::optional<std::string> answer = "textures/wood.png";
    const auto chooser = [&](const ui::FileDialogRequest& request) -> Result<std::optional<std::string>> {
        requests.push_back(request);
        return {answer, {}};
    };
    app.file_dialog = chooser;
    app.action("sections-tab-display");

    const auto& group = app.observed("texture");
    require(group.role == SemanticRole::group && group.name == "Texture" && group.actions.empty() && !group.focusable,
            "Texture must expose a group named by its caption's property");
    const auto& field = app.observed("texture-path");
    require(field.role == SemanticRole::text_input && field.name == "Texture" && field.value == "" &&
                field.actions == std::vector<SemanticAction>{{"activate", "item.texture"}},
            "The texture path must expose an editable text_input with its path");
    const auto& browse = app.observed("texture-browse");
    require(browse.role == SemanticRole::button && browse.name == "Browse\xe2\x80\xa6" &&
                browse.actions == std::vector<SemanticAction>{{"activate", "item.texture.browse"}},
            "Browse must expose a button requesting the chooser");
    const auto& caption = app.view.tree->get(*app.view.tree->find("texture-caption"))->properties;
    require(caption.find("label_for")->second == Property{NodeReference{"texture-path"}} && status().empty(),
            "The caption names the path field, and an empty path shows no status");

    // Tab reaches the path field after Material, then Browse.
    app.focus_id("material");
    input(KeyDown{Key::tab});
    require(app.focused_on("texture-path"), "Tab must reach the texture path after Material");
    input(KeyDown{Key::tab});
    require(app.focused_on("texture-browse"), "Tab must reach Browse after the texture path");

    // Typing edits the path like any text field; the host checks every presented path.
    app.focus_id("texture-path");
    input(kumihimo::TextInput{"notes.txt"});
    require(app.state.item().texture.text == "notes.txt" && app.observed_value("texture-path") == "notes.txt" &&
                status() == "Not an image file." && app.view.tree->find("modified-badge"),
            "A path of another type must show the host's type status and mark the item modified");
    replace("textures/missing.png");
    require(status() == "File not found.", "A missing image must show the host's file status");
    replace("textures/brick.png");
    require(status().empty() && app.state.history.cursor == 1,
            "An existing image shows no status, and typing into the field is one history entry");

    // Browse requests the chooser from the published path; the host opens it after dispatch.
    app.focus_id("texture-browse");
    input(Activate{});
    require(app.browse && app.browse->item == "cube" && app.browse->request.initial_path == "textures/brick.png" &&
                app.browse->request.options == reflected("texture").file &&
                app.browse->request.owner == app.state.item().texture.owner &&
                app.browse->request.revision == app.state.item().texture.revision &&
                app.state.item().texture.text == "textures/brick.png" && requests.empty(),
            "Browse must only request a chooser for the shown item's path");
    app.open_file_dialog();
    const auto& chosen = app.state.item().texture;
    require(!app.browse && requests.size() == 1 && chosen.text == "textures/wood.png" &&
                chosen.caret == chosen.text.size() && chosen.anchor == chosen.caret && app.state.history.cursor == 2 &&
                app.observed_value("texture-path") == "textures/wood.png" && app.focused_on("texture-browse") &&
                status().empty(),
            "A chosen file must replace the path as one history entry and keep focus on Browse");

    // Cancel changes nothing; a chooser that cannot open shows the error notice.
    answer.reset();
    input(Activate{});
    app.open_file_dialog();
    require(requests.size() == 2 && app.state.item().texture.text == "textures/wood.png" &&
                app.state.history.cursor == 2 && app.feedback.empty(),
            "A cancelled chooser must change nothing");
    app.file_dialog = [](const ui::FileDialogRequest&) -> Result<std::optional<std::string>> {
        return {std::nullopt, {{"file_dialog_show", Severity::error, "/file_dialog", "Injected failure"}}};
    };
    input(Activate{});
    app.open_file_dialog();
    require(app.feedback_shown() && app.state.item().texture.text == "textures/wood.png",
            "A chooser failure must show the error notice and keep the path");
    app.file_dialog = {};
    input(Activate{});
    app.open_file_dialog();
    require(app.feedback.find("No file chooser") != std::string::npos, "A missing chooser must fail closed");

    // An answer for a path edited while the chooser was open is stale and changes nothing.
    app.file_dialog = chooser;
    answer = "textures/marble.jpg";
    input(Activate{});
    app.focus_id("texture-path");
    input(KeyDown{Key::backspace});
    app.open_file_dialog();
    require(app.state.item().texture.text == "textures/wood.pn" &&
                app.feedback.find("changed while the chooser was open") != std::string::npos && app.feedback_shown(),
            "A stale answer must keep the edited path and say why");
    app.focus_id("texture-browse");
    input(Activate{});
    app.open_file_dialog();
    require(app.state.item().texture.text == "textures/marble.jpg" && app.feedback.empty() && status().empty(),
            "A later answer applies and clears the feedback");

    // Undo and Redo restore the path; the command palette and agents reach the same commands.
    const auto entries = app.state.history.cursor;
    input(KeyDown{Key::z, {.control = true}});
    require(app.state.item().texture.text == "textures/wood.pn" && status() == "Not an image file.",
            "Undo must restore the previous path and its status");
    input(KeyDown{Key::y, {.control = true}});
    require(app.state.item().texture.text == "textures/marble.jpg" && app.state.history.cursor == entries,
            "Redo must reapply the chosen path");
    answer = "textures/brick.png";
    input(KeyDown{Key::p, {.shift = true, .control = true}});
    input(kumihimo::TextInput{"texture file"});
    input(KeyDown{Key::enter});
    require(app.browse && !app.state.palette, "Choose texture file in the palette must request the chooser");
    app.open_file_dialog();
    require(app.state.item().texture.text == "textures/brick.png", "The palette's chooser answer must apply");
    require(app.choose_texture("sphere", "textures/marble.jpg").status == CommandOutcomeStatus::success &&
                app.find_item("sphere")->texture.text == "textures/marble.jpg" && app.state.selected == "cube",
            "An agent can set another item's texture without a chooser");
    require(app.choose_texture("sphere", "a\nb").status == CommandOutcomeStatus::error &&
                app.find_item("sphere")->texture.text == "textures/marble.jpg",
            "A path the field would reject must reject the typed command");

    // Every item keeps its own path, and Reset empties it.
    app.action("hierarchy-item-sphere");
    require(app.observed_value("texture-path") == "textures/marble.jpg", "Another item must show its own texture");
    app.action("hierarchy-item-cube");
    require(app.observed_value("texture-path") == "textures/brick.png", "Returning must show the item's texture");
    app.action("tool-reset");
    require(app.state.item().texture.text.empty() && app.observed_value("texture-path").empty() && status().empty(),
            "Reset must empty the texture path");
}
void color_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    app.action("sections-tab-display");
    const auto trigger = app.observed("display-color");
    require(trigger.role == SemanticRole::color_picker && trigger.name == "Display color" &&
                trigger.value == "#808080" && trigger.expanded == false &&
                trigger.actions == std::vector<SemanticAction>{{"activate", "color.toggle"}},
            "Display color must expose a named color picker with the accepted hex value");
    const auto panel_node = app.view.tree->find("display-color-panel");
    require(panel_node && std::none_of(app.view.layout->boxes.begin(), app.view.layout->boxes.end(),
                                       [&](const LayoutBox& box) { return box.node == *panel_node; }),
            "A closed Display color panel must not be shown");
    app.focus_id("purpose");
    input(KeyDown{Key::tab});
    require(app.focused_on("display-color"), "Tab must reach Display color after Purpose");
    auto executions = app.executions;
    input(KeyDown{Key::down, {.alt = true}});
    require(app.state.menu == OpenMenu::color && app.executions == executions + 1 &&
                app.focused_on("display-color-area") && app.observed("display-color").expanded == true &&
                app.observed("display-color-panel").role == SemanticRole::group &&
                app.observed_name("display-color-area") == "Saturation 0%, value 50%" &&
                app.observed_name("display-color-hue") == "Hue 0 degrees",
            "Alt+Down must open the panel at the area");
    const auto field = app.view.box("display-color").border_box;
    const auto panel = app.view.box("display-color-panel").border_box;
    require(panel.origin.x == field.origin.x && (panel.origin.y >= field.origin.y + field.size.height ||
                                                 panel.origin.y + panel.size.height <= field.origin.y),
            "The panel must sit beside the trigger");
    input(KeyDown{Key::right});
    input(KeyDown{Key::up});
    require(app.state.item().color == HsvColor{0, 0.05, 0.55} && app.executions == executions + 3 &&
                app.state.menu == OpenMenu::color && app.focused_on("display-color-area") &&
                app.observed_value("display-color") == format_hex_color(to_color({0, 0.05, 0.55})) &&
                app.view.tree->find("modified-badge"),
            "Area arrows must adjust saturation and value, keep the panel open and mark the item");
    require(app.view.styles[app.view.tree->find("display-color-swatch")->index].background ==
                to_color(app.state.item().color),
            "The swatch must show the accepted color");
    input(KeyDown{Key::tab});
    input(KeyDown{Key::right});
    require(app.focused_on("display-color-hue") && app.state.item().color == HsvColor{5, 0.05, 0.55},
            "Tab must reach the hue strip, whose arrows adjust hue");
    input(KeyDown{Key::tab});
    require(app.state.menu == OpenMenu::none && !app.focused_on("display-color") &&
                app.state.item().color == HsvColor{5, 0.05, 0.55},
            "Tab past the hue strip must close the panel and continue from the trigger");
    const auto press = [&](std::string_view id) {
        const auto point = app.view.reachable(id);
        input(PointerDown{{1}, point}, CommandSource::pointer);
        input(PointerUp{{1}, point}, CommandSource::pointer);
    };
    const auto at = [&](std::string_view id, float x, float y) {
        const auto content = app.view.box(id).content_box();
        return Point{content.origin.x + x * content.size.width, content.origin.y + y * content.size.height};
    };
    press("display-color");
    require(app.state.menu == OpenMenu::color && app.focused_on("display-color-area"),
            "A press on the trigger must open the panel");
    executions = app.executions;
    input(PointerDown{{1}, at("display-color-area", 0.25f, 0.25f)}, CommandSource::pointer);
    input(PointerMove{{1}, at("display-color-area", 0.75f, 0.5f)}, CommandSource::pointer);
    require(app.state.item().color == HsvColor{5, 0.75, 0.5} && app.executions == executions + 2,
            "A press and drag on the area must request the colors under the pointer");
    input(PointerUp{{1}, at("display-color-area", 0.75f, 0.5f)}, CommandSource::pointer);
    require(app.state.item().color == HsvColor{5, 0.75, 0.5} && app.executions == executions + 2 &&
                app.state.menu == OpenMenu::color,
            "An unchanged release must not repeat the command or close the panel");
    const auto thumb = app.view.box("display-color-area-thumb").border_box;
    const auto area = app.view.box("display-color-area").content_box();
    require(std::abs(thumb.origin.x + 6 - (area.origin.x + 120)) < 1e-3f &&
                std::abs(thumb.origin.y + 6 - (area.origin.y + 60)) < 1e-3f,
            "The area thumb must follow the accepted saturation and value");
    press("display-color-hue");
    require(app.focused_on("display-color-hue") && app.state.item().color == HsvColor{180, 0.75, 0.5},
            "A pointer press on the hue strip must select its hue");
    executions = app.executions;
    press("hierarchy-item-sphere");
    require(app.state.menu == OpenMenu::none && app.state.selected == "cube" && app.executions == executions + 1 &&
                app.focused_on("display-color"),
            "An outside press must close the panel through its toggle command without clicking through");
    input(Activate{});
    input(KeyDown{Key::left});
    input(KeyDown{Key::escape});
    require(app.state.menu == OpenMenu::none && app.focused_on("display-color") &&
                app.state.item().color == HsvColor{180, 0.7, 0.5},
            "Escape must close the panel and keep the applied color");
    input(Activate{});
    input(KeyDown{Key::enter});
    require(app.state.menu == OpenMenu::none && app.focused_on("display-color"),
            "Enter must close the panel and return focus to the trigger");
    const auto cube = app.state.item().color;
    app.action("hierarchy-item-sphere");
    require(app.state.item().color == default_color && app.observed_value("display-color") == "#808080",
            "Another item must show its own Display color");
    app.action("hierarchy-item-cube");
    require(app.state.item().color == cube, "Returning to an item must retain its Display color");
    app.action("tool-reset");
    require(app.state.item().color == default_color && !app.view.tree->find("modified-badge"),
            "Reset must restore the Display color");
}
void scale_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto caption = [&] {
        return std::get<std::string>(app.view.tree->get(*app.view.tree->find("scale-caption"))->properties.at("text"));
    };
    const auto& initial = app.observed("scale");
    require(initial.role == SemanticRole::number_input && initial.name == "Scale" && initial.value == "1" &&
                initial.actions == std::vector<SemanticAction>{{"activate", "item.scale"}} && caption() == "Scale",
            "Scale must expose a named number input with its accepted text");
    app.focus_id("amount");
    input(KeyDown{Key::tab});
    require(app.view.focused == app.view.tree->find("scale"), "Tab must reach Scale after Amount");
    auto executions = app.executions;
    input(KeyDown{Key::up});
    require(app.state.item().scale == 1.1 && app.state.item().scale_draft.text == "1.1" &&
                app.observed_value("scale") == "1.1" && app.executions == executions + 1,
            "Up must step and accept through one ordinary command");
    input(KeyDown{Key::down});
    input(KeyDown{Key::down});
    require(app.state.item().scale == .9 && app.observed_value("scale") == "0.9",
            "Down must step without binary noise");

    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"2.5"});
    require(app.state.item().scale == .9 && app.state.item().scale_draft.text == "2.5" &&
                app.observed_value("scale") == "2.5" && caption() == "Scale *",
            "Typing must change only the draft and mark it pending");
    input(KeyDown{Key::home});
    input(KeyDown{Key::end});
    input(KeyDown{Key::backspace});
    input(kumihimo::TextInput{"7"});
    require(app.state.item().scale_draft.text == "2.7", "Draft editing keys must edit the Scale text");
    executions = app.executions;
    input(KeyDown{Key::enter});
    require(app.state.item().scale == 2.7 && app.state.item().scale_draft.caret == 3 && caption() == "Scale" &&
                app.executions == executions + 1 && app.feedback.empty(),
            "Enter must apply a valid draft");

    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"2,5"});
    const auto invalid = app.state.item();
    executions = app.executions;
    for (const auto key : {Key::enter, Key::up}) {
        input(KeyDown{key});
        require(app.state.item() == invalid && app.executions == executions &&
                    app.edit_diagnostics.front().code == "number_syntax" &&
                    app.feedback == "Scale could not finish. Enter a number from 0 to 10." &&
                    app.observed_value("scale") == "2,5",
                "An invalid draft must reject apply and step, keeping its text and the accepted value");
    }
    input(KeyDown{Key::escape});
    require(app.state.item().scale == 2.7 && app.state.item().scale_draft.text == "2.7" && app.feedback.empty() &&
                caption() == "Scale",
            "Escape must restore the accepted text and clear feedback");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"12"});
    input(KeyDown{Key::enter});
    require(app.state.item().scale == 2.7 && app.edit_diagnostics.front().code == "number_out_of_range",
            "An out-of-range draft must be rejected");
    input(KeyDown{Key::backspace});
    input(KeyDown{Key::enter});
    input(KeyDown{Key::up});
    require(app.state.item().scale == 1.1, "A corrected draft must apply and step");

    app.focus_id("name");
    for (const auto* part : {"scale-increase", "scale-increase", "scale-decrease"}) {
        const auto point = app.view.reachable(part);
        executions = app.executions;
        input(PointerDown{{1}, point}, CommandSource::pointer);
        input(PointerUp{{1}, point}, CommandSource::pointer);
        require(app.executions == executions + 1, "A step part must step once per press");
    }
    require(app.state.item().scale == 1.2 && app.observed_value("scale") == "1.2" &&
                app.view.focused == app.view.tree->find("scale"),
            "Step parts must focus Scale and step from its accepted text");
    const auto field = app.view.reachable("scale-field");
    executions = app.executions;
    input(PointerDown{{1}, field}, CommandSource::pointer);
    input(PointerUp{{1}, field}, CommandSource::pointer);
    require(app.executions == executions && app.state.item().scale == 1.2, "Clicking the field must only focus it");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"10"});
    input(KeyDown{Key::enter});
    input(KeyDown{Key::up});
    require(app.state.item().scale == 10 && app.observed_value("scale") == "10", "Steps must clamp to the maximum");
    input(KeyDown{Key::backspace});
    const auto pending = app.state.item();

    app.action("hierarchy-item-sphere");
    require(app.state.item().scale == 1 && app.observed_value("scale") == "1", "Another item must show its own Scale");
    app.action("hierarchy-item-cube");
    require(app.state.item() == pending && app.observed_value("scale") == "1" && caption() == "Scale *",
            "Returning to an item must retain its accepted Scale and pending draft");
}
void position_smoke() {
    App app;
    // Leave room below the card for every General row.
    app.resize({960, 540 + status_bar_height});
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto caption = [&] {
        return std::get<std::string>(
            app.view.tree->get(*app.view.tree->find("position-caption"))->properties.at("text"));
    };
    const auto focused = [&](std::string_view id) { return app.view.focused == app.view.tree->find(id); };
    const auto nodes = app.view.inspection.semantics.nodes;
    const auto group = std::find_if(nodes.begin(), nodes.end(), [](const auto& node) { return node.id == "position"; });
    require(group != nodes.end() && group->role == SemanticRole::group && group->name == "Position" &&
                group->actions.empty() && caption() == "Position",
            "Position must expose a named group");
    for (const auto& [id, name, action] :
         std::vector<std::tuple<const char*, const char*, const char*>>{{"position-x", "X", "item.position.x"},
                                                                        {"position-y", "Y", "item.position.y"},
                                                                        {"position-z", "Z", "item.position.z"}}) {
        const auto& component = app.observed(id);
        require(component.role == SemanticRole::number_input && component.name == name && component.value == "0" &&
                    component.actions == std::vector<SemanticAction>{{"activate", action}} &&
                    &nodes[component.parent] == &*group,
                "Each Position component must be a named number input inside the group");
    }
    app.focus_id("scale");
    for (const auto* id : {"position-x", "position-y", "position-z"}) {
        input(KeyDown{Key::tab});
        require(focused(id), "Tab must visit each Position component after Scale");
    }
    input(KeyDown{Key::tab, {.shift = true}});
    require(focused("position-y"), "Shift+Tab must return through the components");

    auto executions = app.executions;
    input(KeyDown{Key::up});
    require(app.state.item().position == std::array<double, 3>{0, .1, 0} &&
                app.state.item().position_draft[1].text == "0.1" && app.observed_value("position-y") == "0.1" &&
                app.executions == executions + 1,
            "Up must step only the focused component through its own command");
    input(KeyDown{Key::tab});
    input(KeyDown{Key::down});
    input(KeyDown{Key::down});
    require(app.state.item().position[2] == -.2 && app.observed_value("position-z") == "-0.2",
            "Down must step below zero without binary noise");

    app.focus_id("position-x");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"12.5"});
    require(app.state.item().position[0] == 0 && app.observed_value("position-x") == "12.5" &&
                caption() == "Position *",
            "Typing must change only that component's draft and mark Position pending");
    executions = app.executions;
    input(KeyDown{Key::enter});
    require(app.state.item().position == std::array<double, 3>{12.5, .1, -.2} && caption() == "Position" &&
                app.executions == executions + 1 && app.feedback.empty(),
            "Enter must apply the focused component");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"x"});
    const auto invalid = app.state.item();
    input(KeyDown{Key::enter});
    require(app.state.item() == invalid && app.edit_diagnostics.front().code == "number_syntax" &&
                app.feedback == "Position could not finish. Enter a number from -1000 to 1000.",
            "An invalid component draft must be rejected with Position feedback");
    input(KeyDown{Key::escape});
    require(app.state.item().position_draft[0].text == "12.5" && app.feedback.empty() && caption() == "Position",
            "Escape must restore the component's accepted text");

    const auto point = app.view.reachable("position-z-field");
    executions = app.executions;
    input(PointerDown{{1}, point}, CommandSource::pointer);
    input(PointerUp{{1}, point}, CommandSource::pointer);
    require(focused("position-z") && app.executions == executions, "Clicking a component must only focus it");
    const auto x = app.view.box("position-x").border_box;
    const auto z = app.view.box("position-z").border_box;
    require(std::abs(x.size.width - z.size.width) < 1e-3f && z.origin.x > x.origin.x &&
                std::abs(x.origin.x - app.view.box("scale").border_box.origin.x) < 1e-3f,
            "Components must share the control column equally from its leading edge");
    require(app.view.tree->find("modified-badge").has_value(), "A moved item must show the Modified badge");

    app.action("hierarchy-item-sphere");
    require(app.state.item().position == std::array<double, 3>{} && app.observed_value("position-x") == "0",
            "Another item must show its own Position");
    app.action("hierarchy-item-cube");
    require(app.state.item().position == std::array<double, 3>{12.5, .1, -.2} &&
                app.observed_value("position-x") == "12.5",
            "Returning to an item must retain its Position");
    app.resize({492, 540 + status_bar_height});
    const auto pane = app.view.box("inspector").padding_box();
    const auto narrow = app.view.box("position-z").border_box;
    require(narrow.origin.x + narrow.size.width <= pane.origin.x + pane.size.width &&
                std::abs(app.view.box("position-x").border_box.size.width - narrow.size.width) < 1e-3f,
            "Position components must fit the minimum Inspector pane");
    const auto revision = app.state.item().position_draft[0].revision;
    app.action("tool-reset");
    require(app.state.item().position == std::array<double, 3>{} && app.state.item().position_draft[0].text == "0" &&
                app.state.item().position_draft[0].revision == revision + 1 && !app.view.tree->find("modified-badge"),
            "Reset must restore Position and clear the badge");
}
void scrub_smoke() {
    App app;
    // Leave room below the card for every General row.
    app.resize({960, 540 + status_bar_height});
    std::chrono::microseconds time{};
    auto input = [&](auto event) { app.input({++time, event}, CommandSource::pointer); };
    const auto focused = [&](std::string_view id) { return app.view.focused == app.view.tree->find(id); };
    const Color pressed{.8f, .87f, .98f, 1}; // The active control background.
    const auto active = [&](std::string_view id) {
        return app.view.styles[app.view.tree->find(id)->index].background == pressed;
    };
    app.focus_id("name");
    const auto start = app.view.reachable("scale-label");
    const auto at = [&](float dx, float dy = 0) { return Point{start.x + dx, start.y + dy}; };
    require(app.horizontal_cursor(start) && app.horizontal_cursor(app.view.reachable("position-y-field")) &&
                !app.horizontal_cursor(app.view.reachable("scale-increase")) &&
                !app.horizontal_cursor(app.view.reachable("name")),
            "Scrubbable fields, not step parts or text inputs, must show the horizontal cursor");
    auto executions = app.executions;
    input(PointerDown{{1}, start});
    require(focused("scale") && active("scale") && app.executions == executions,
            "A press on the Scale label must focus and press Scale without a command");
    input(PointerMove{{1}, at(2, 20)});
    require(app.executions == executions, "Travel below the threshold must not scrub");
    input(PointerMove{{1}, at(12, 30)});
    require(app.state.item().scale == 1.3 && app.state.item().scale_draft.text == "1.3" &&
                app.observed_value("scale") == "1.3" && app.executions == executions + 1 && active("scale"),
            "Dragging right must step Scale by 0.1 per 4 units through one command");
    input(PointerMove{{1}, at(15.5f)});
    require(app.executions == executions + 1, "An unchanged step count must not run a command");
    input(PointerMove{{1}, at(4000)});
    input(PointerMove{{1}, at(5000)});
    require(app.state.item().scale == 10 && app.executions == executions + 2,
            "Scrubbing must clamp to the maximum and skip unchanged clamped values");
    input(PointerMove{{1}, at(-8)});
    require(app.state.item().scale == .8 && app.observed_value("scale") == "0.8",
            "Scrubbing back must step from the start value without binary noise");
    input(KeyDown{Key::escape});
    require(app.state.item().scale == 1 && app.state.item().scale_draft.text == "1" && !active("scale"),
            "Escape must restore the value the scrub started at");
    executions = app.executions;
    input(PointerUp{{1}, at(30)});
    require(app.state.item().scale == 1 && app.executions == executions,
            "The release after cancellation must not run a command");

    input(PointerDown{{1}, start});
    input(PointerUp{{1}, at(20)});
    require(app.state.item().scale == 1.5 && app.feedback.empty(), "A release must apply its own steps");
    executions = app.executions;
    input(PointerDown{{1}, start});
    input(PointerUp{{1}, at(1)});
    require(app.executions == executions && focused("scale") && app.state.item().scale == 1.5,
            "A click on the label must only focus Scale");

    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"2.5"});
    input(PointerDown{{1}, start});
    input(PointerMove{{1}, at(-8)});
    require(app.state.item().scale == 2.3 && app.state.item().scale_draft.text == "2.3",
            "A valid pending draft must be the start value");
    input(PointerCancel{{1}});
    require(app.state.item().scale == 2.3 && !active("scale"), "PointerCancel must keep the last scrubbed value");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"2,5"});
    const auto invalid = app.state.item();
    input(PointerDown{{1}, start});
    input(PointerMove{{1}, at(12)});
    require(app.state.item() == invalid && app.feedback == "Scale could not finish. Enter a number from 0 to 10.",
            "An invalid draft must reject the scrub and keep its text");
    input(PointerMove{{1}, at(30)});
    input(PointerUp{{1}, at(30)});
    require(app.state.item() == invalid, "A rejected scrub must not resume");
    input(KeyDown{Key::escape});
    require(app.state.item().scale_draft.text == "2.3", "Escape must still revert the draft afterwards");

    const auto y = app.view.reachable("position-y-label");
    input(PointerDown{{1}, y});
    input(PointerMove{{1}, Point{y.x - 20, y.y}});
    require(focused("position-y") && app.state.item().position == std::array<double, 3>{0, -.5, 0} &&
                app.observed_value("position-y") == "-0.5" && active("position-y"),
            "A Position component must scrub through its own command");
    input(KeyDown{Key::tab});
    require(focused("position-z") && !active("position-y") && app.state.item().position[1] == -.5,
            "Tab must end the scrub, keep its value and move focus");
    executions = app.executions;
    input(PointerMove{{1}, Point{y.x + 40, y.y}});
    input(PointerUp{{1}, Point{y.x + 40, y.y}});
    require(app.executions == executions, "Moves after an ended scrub must not run commands");
    const auto point = app.view.reachable("scale-increase");
    input(PointerDown{{1}, point});
    input(PointerUp{{1}, point});
    require(app.state.item().scale == 2.4, "Step parts must keep stepping once per press");

    const auto edited = app.state.item();
    app.action("hierarchy-item-sphere");
    require(app.state.item().scale == 1 && app.state.item().position[1] == 0, "Scrubs must edit only their item");
    app.action("hierarchy-item-cube");
    require(app.state.item() == edited, "The scrubbed item must retain its values");
}
void reorder_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::pointer) { app.input({++time, event}, source); };
    const auto order = [&] {
        std::vector<std::string> ids;
        for (std::size_t i = 1; i < 5; ++i) ids.push_back(app.state.items[i].id);
        return ids;
    };
    // Rows in painted order, from their accepted layout.
    const auto above = [&](const char* a, const char* b) {
        return app.view.box(std::string("hierarchy-item-") + a).border_box.origin.y <
               app.view.box(std::string("hierarchy-item-") + b).border_box.origin.y;
    };
    const auto style = [&](const char* id) -> const ResolvedStyle& {
        return app.view.styles[app.view.tree->find(std::string("hierarchy-item-") + id)->index];
    };
    const auto row = [&](const char* id, float fraction) {
        const auto rect = app.view.box(std::string("hierarchy-item-") + id).border_box;
        return Point{rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height * fraction};
    };
    const auto info = take(app.view.commands.lookup("item.move"));
    require(info.descriptor.parameters.size() == 3 && info.state.enabled && app.view.commands.permits_object("light"),
            "item.move must be a typed command over published item IDs");
    app.action("enabled");
    const auto cube = app.state.item();
    require(order() == std::vector<std::string>{"cube", "sphere", "light", "camera"}, "Unexpected initial order");

    auto executions = app.executions;
    input(PointerDown{{1}, row("cube", .5f)});
    input(PointerMove{{1}, row("cube", .6f)});
    require(!app.reordering() && !drag_source(app), "Travel below the threshold must not drag");
    input(PointerMove{{1}, row("light", .8f)});
    require(app.reordering() && drag_source(app) == "cube" &&
                drop_target(app) == CollectionDropTarget{"light", DropPlacement::after} &&
                style("cube").opacity == .45f && style("cube").composition == Composition::layer &&
                style("light").box_shadow && style("light").box_shadow->inset &&
                style("light").box_shadow->offset.y < 0 && app.executions == executions,
            "Dragging must dim the source and mark the insertion point without a command");
    {
        const auto pointer = row("light", .8f);
        const auto chip = app.view.box("hierarchy-drag-preview").border_box;
        const auto under = take(hit_test(app.view.hit(), {chip.origin.x + 4, chip.origin.y + 4})).target;
        require(chip.origin == Point{pointer.x + 14, pointer.y + 14} &&
                    app.text_of("hierarchy-drag-preview-label") == "Cube" &&
                    under != app.view.tree->find("hierarchy-drag-preview") &&
                    under != app.view.tree->find("hierarchy-drag-preview-label") &&
                    app.unobserved("hierarchy-drag-preview") && app.unobserved("hierarchy-drag-preview-label"),
                "The dragged row's name must follow the pointer without pointer input or a semantic entry");
    }
    {
        // The dimmed row is one layer holding its own commands at full strength, so its opaque selected fill
        // hides its elevation shadow; per-command alpha would let the shadow show through the fill.
        const auto& commands = app.view.paint.commands;
        const auto first = std::find_if(commands.begin(), commands.end(),
                                        [](const DrawCommand& c) { return std::holds_alternative<PushLayer>(c); });
        const auto last = std::find_if(first, commands.end(),
                                       [](const DrawCommand& c) { return std::holds_alternative<PopLayer>(c); });
        const auto cube_row = app.view.box("hierarchy-item-cube").border_box;
        require(
            first != commands.end() && last != commands.end() && std::get<PushLayer>(*first).opacity == .45f &&
                std::count_if(commands.begin(), commands.end(),
                              [](const DrawCommand& c) { return std::holds_alternative<PushLayer>(c); }) == 1 &&
                std::any_of(first, last,
                            [&](const DrawCommand& c) {
                                const auto* fill = std::get_if<DrawRect>(&c);
                                return fill && fill->rect == cube_row && fill->color.a == 1;
                            }) &&
                std::any_of(first, last, [](const DrawCommand& c) { return std::holds_alternative<DrawShadow>(c); }),
            "The dragged row must paint inside one layer at its drag opacity");
        CpuFrameCapture frames;
        const auto capture = [&](UiDrawList paint) {
            std::erase_if(paint.commands, [](const auto& c) { return std::holds_alternative<DrawGlyphRun>(c); });
            return take(frames.capture({0, app.viewport, 1, take(capture_extent(app.viewport, 1)), &paint}));
        };
        const auto at = [&](const CapturedImage& image) {
            const auto offset = (std::size_t(cube_row.origin.y + cube_row.size.height - 2) * image.extent.width +
                                 std::size_t(cube_row.origin.x + cube_row.size.width / 2)) *
                                4;
            return std::array<int, 4>{image.pixels[offset], image.pixels[offset + 1], image.pixels[offset + 2],
                                      image.pixels[offset + 3]};
        };
        // The same row without its shadow, and the same commands faded one by one.
        auto unshadowed = app.view.paint, flattened = app.view.paint;
        unshadowed.commands.erase(
            std::find_if(unshadowed.commands.begin() + (first - commands.begin()), unshadowed.commands.end(),
                         [](const DrawCommand& c) { return std::holds_alternative<DrawShadow>(c); }));
        for (auto it = flattened.commands.begin() + (first - commands.begin()) + 1;
             it != flattened.commands.begin() + (last - commands.begin()); ++it)
            std::visit(
                [](auto& command) {
                    if constexpr (requires { command.color; }) command.color.a *= .45f;
                },
                *it);
        std::erase_if(flattened.commands, [](const DrawCommand& c) {
            return std::holds_alternative<PushLayer>(c) || std::holds_alternative<PopLayer>(c);
        });
        const auto grouped = at(capture(app.view.paint));
        require(grouped == at(capture(unshadowed)) && grouped != at(capture(flattened)),
                "The layer must hide the row's own shadow under its fill, unlike per-command alpha");
    }
    input(PointerMove{{1}, row("camera", .2f)});
    require(drop_target(app) == CollectionDropTarget{"camera", DropPlacement::before} && !style("light").box_shadow &&
                style("camera").box_shadow->offset.y > 0 &&
                app.view.box("hierarchy-drag-preview").border_box.origin ==
                    Point{row("camera", .2f).x + 14, row("camera", .2f).y + 14},
            "The insertion point and the preview must follow the pointer");
    input(PointerMove{{1}, row("cube", .8f)});
    require(drag_source(app) == "cube" && !drop_target(app),
            "A position that would not move the item must show no insertion point");
    input(PointerMove{{1}, row("light", .8f)});
    double now = 10;
    app.present(now);
    app.transitions.settle();
    const auto dragged_from = app.view.box("hierarchy-item-cube").border_box;
    input(PointerUp{{1}, row("light", .8f)});
    {
        // The dropped row glides from where it was shown, and input finds it where it is presented.
        const auto cube_node = *app.view.tree->find("hierarchy-item-cube");
        const auto shown = [&](double at) {
            app.present(at);
            return app.view.presented_inspection().elements[cube_node.index].geometry->border_box;
        };
        const auto target = app.view.box("hierarchy-item-cube").border_box;
        require(target.origin.y > dragged_from.origin.y && shown(now) == dragged_from,
                "A dropped row starts at its place before the drop");
        const auto gliding = shown(now + .06);
        const Point middle{gliding.origin.x + gliding.size.width / 2, gliding.origin.y + 2};
        require(gliding.origin.y > dragged_from.origin.y && gliding.origin.y < target.origin.y &&
                    take(hit_test(app.view.hit(), middle)).target == cube_node && app.animating(now + .06),
                "A dropped row glides toward its new place where input finds it");
        require(shown(now + .2) == target && &app.present(now + .2) == &app.view.paint && !app.moves.running(now + .2),
                "The row settles exactly at its new place");
    }
    require(order() == std::vector<std::string>{"sphere", "light", "cube", "camera"} &&
                app.executions == executions + 1 && app.state.selected == "cube" && app.state.item() == cube &&
                !drag_source(app) && !drop_target(app) && style("cube").opacity == 1 &&
                !app.view.tree->find("hierarchy-drag-preview") && style("cube").composition == Composition::direct &&
                std::none_of(app.view.paint.commands.begin(), app.view.paint.commands.end(),
                             [](const DrawCommand& c) { return std::holds_alternative<PushLayer>(c); }) &&
                above("light", "cube") && above("cube", "camera"),
            "A drop must move the item once, keep its data and selection, and clear the feedback");

    executions = app.executions;
    input(PointerDown{{1}, row("camera", .5f)});
    input(PointerMove{{1}, row("scene", .9f)});
    require(drop_target(app) == CollectionDropTarget{"scene", DropPlacement::after},
            "Below the Scene row must be the first child position");
    input(KeyDown{Key::escape}, CommandSource::keyboard);
    require(!app.reordering() && !drag_source(app) && order()[0] == "sphere" && app.executions == executions &&
                !app.view.tree->find("hierarchy-drag-preview"),
            "Escape must cancel without moving and remove the preview");
    input(PointerUp{{1}, row("scene", .9f)});
    require(app.executions == executions && app.state.selected == "cube",
            "The release after cancellation must neither move nor select");

    input(PointerDown{{1}, row("camera", .5f)});
    input(PointerMove{{1}, row("scene", .9f)});
    input(PointerUp{{1}, row("scene", .9f)});
    require(order() == std::vector<std::string>{"camera", "sphere", "light", "cube"} && above("camera", "sphere"),
            "Dropping below Scene must move the item first");
    input(PointerDown{{1}, row("sphere", .5f)});
    input(PointerMove{{1}, row("light", .5f)});
    input(PointerCancel{{1}});
    require(!drag_source(app) && order()[1] == "sphere", "PointerCancel must cancel without moving");

    // Scene cannot move; its drag stays an ordinary press and the release selects it.
    input(PointerDown{{1}, row("scene", .3f)});
    input(PointerMove{{1}, row("scene", .8f)});
    require(!app.reordering() && !drag_source(app), "The Scene row must not drag");
    input(PointerUp{{1}, row("scene", .8f)});
    require(app.state.selected == "scene", "A press and release on Scene must still select it");
    app.action("hierarchy-item-cube");
    executions = app.executions;
    input(PointerDown{{1}, row("light", .5f)});
    input(PointerUp{{1}, row("light", .5f)});
    require(app.state.selected == "light" && app.executions == executions + 1,
            "A click without travel must select the row");

    app.focus_id("hierarchy-item-light");
    input(KeyDown{Key::up, {.alt = true}}, CommandSource::keyboard);
    require(order() == std::vector<std::string>{"camera", "light", "sphere", "cube"} &&
                app.focused_on("hierarchy-item-light"),
            "Alt+Up must move the focused row one place and keep its focus");
    input(KeyDown{Key::up, {.alt = true}}, CommandSource::keyboard);
    executions = app.executions;
    input(KeyDown{Key::up, {.alt = true}}, CommandSource::keyboard);
    require(order()[0] == "light" && app.executions == executions, "Alt+Up on the first child must do nothing");
    input(KeyDown{Key::down, {.alt = true}}, CommandSource::keyboard);
    require(order() == std::vector<std::string>{"camera", "light", "sphere", "cube"} &&
                app.focused_on("hierarchy-item-light") && app.state.selected == "light",
            "Alt+Down must move the row back without changing selection");
    const auto rejected = app.move("scene", {"light", DropPlacement::after});
    require(rejected.status != CommandOutcomeStatus::success && rejected.diagnostics.front().code == "item_move" &&
                order()[1] == "light",
            "item.move must reject moving the Scene root");
}
void color_drop_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::pointer) { app.input({++time, event}, source); };
    const auto color = [&](std::string_view id) {
        return std::find_if(app.state.items.begin(), app.state.items.end(),
                            [&](const Item& item) { return item.id == id; })
            ->color;
    };
    const auto row = [&](const char* id) { return app.view.center(std::string("hierarchy-item-") + id); };
    const auto ring = [&](const char* id) {
        return app.view.styles[app.view.tree->find(std::string("hierarchy-item-") + id)->index].outline;
    };
    // The rows showing the droppable border, in Hierarchy order.
    const auto droppable = [&] {
        std::vector<std::string> rows;
        for (const auto& item : app.state.items)
            if (app.view.styles[app.view.tree->find("hierarchy-item-" + item.id)->index].border_color ==
                Color{.45f, .62f, .95f, 1})
                rows.push_back(item.id);
        return rows;
    };
    // Every item with a visible row but the named ones, in Hierarchy order; rows scrolled out of the
    // Hierarchy cannot take a drop, so they are not droppable.
    const auto except = [&](std::initializer_list<std::string_view> skipped) {
        std::vector<std::string> rows;
        for (const auto& item : app.state.items) {
            const auto& box = app.view.box("hierarchy-item-" + item.id);
            const auto visible = box.clip ? intersect(box.border_box, *box.clip) : box.border_box;
            if (visible.size.width > 0 && visible.size.height > 0 &&
                std::find(skipped.begin(), skipped.end(), item.id) == skipped.end())
                rows.push_back(item.id);
        }
        return rows;
    };
    const auto preview = [&]() -> std::optional<Point> {
        if (!app.view.tree->find("color-drag-preview")) return {};
        return app.view.box("color-drag-preview").border_box.origin;
    };
    const auto info = take(app.view.commands.lookup("item.color"));
    require(info.descriptor.parameters.size() == 2 && info.state.enabled && app.view.commands.permits_object("light"),
            "item.color must be a typed command over published item IDs");
    app.action("sections-tab-display");
    app.focus_id("display-color");
    input(KeyDown{Key::down, {.alt = true}}, CommandSource::keyboard);
    input(KeyDown{Key::right}, CommandSource::keyboard);
    input(KeyDown{Key::enter}, CommandSource::keyboard);
    const auto tinted = color("cube");
    require(app.state.menu == OpenMenu::none && tinted != default_color && color("light") == default_color,
            "The shown item needs its own Display color");

    auto executions = app.executions;
    const auto swatch = [&] { return app.view.reachable("display-color"); };
    app.focus_id("purpose");
    input(PointerDown{{1}, swatch()});
    input(PointerMove{{1}, Point{swatch().x + 2, swatch().y + 1}});
    require(!app.dragging_color() && !preview() && app.focused_on("display-color"),
            "A press must focus the swatch, and travel below the threshold must not drag");
    input(PointerMove{{1}, row("light")});
    require(app.dragging_color() && app.color_target() == "light" && ring("light") && ring("light")->dash_length > 0 &&
                preview() == Point{row("light").x + 14, row("light").y + 14} && app.executions == executions &&
                app.state.menu == OpenMenu::none,
            "Dragging must show the preview beside the pointer and ring the target without a command");
    require(droppable() == except({"cube"}) && droppable().size() < app.state.items.size() - 1 &&
                app.color_targets() == droppable() && !ring("sphere") && !ring("scene"),
            "Every row a drop could recolor must show the droppable border, and only the target under the "
            "pointer the ring");
    const auto preview_style = app.view.styles[app.view.tree->find("color-drag-preview")->index];
    const auto under = take(hit_test(app.view.hit(), Point{preview()->x + 10, preview()->y + 10})).target;
    require(preview_style.background == to_color(tinted) && under != app.view.tree->find("color-drag-preview"),
            "The preview must show the dragged color without taking pointer input");
    input(PointerMove{{1}, row("cube")});
    require(app.dragging_color() && !app.color_target() && !ring("cube") && !ring("light") && preview() &&
                droppable() == except({"cube"}),
            "The shown item's own row would change nothing and must show no ring or droppable border");
    input(PointerMove{{1}, app.view.center("dock-stack-right-list")});
    require(!app.color_target() && preview() && droppable() == except({"cube"}),
            "Positions outside the Hierarchy must show no ring but keep the droppable rows");
    input(PointerMove{{1}, row("sphere"), {.shift = true}});
    require(!app.color_target() && droppable().empty(),
            "Shift requests a move, which a Display color drop does not offer, so no row is droppable");
    input(PointerMove{{1}, row("sphere"), {.control = true}});
    require(app.color_target() == "sphere" && droppable() == except({"cube"}),
            "Control requests the copy a Display color drop offers");
    input(PointerMove{{1}, row("light")});
    input(PointerUp{{1}, row("light")});
    require(color("light") == tinted && color("sphere") == default_color && app.executions == executions + 1 &&
                !app.dragging_color() && !app.color_target() && !preview() && !ring("light") && droppable().empty() &&
                app.state.menu == OpenMenu::none && app.state.selected == "cube" &&
                app.state.selection.keys == std::vector<std::string>{"cube"},
            "A drop must copy the color once, keep the selection and leave the panel closed");
    input(KeyDown{Key::z, {.control = true}}, CommandSource::keyboard);
    require(color("light") == default_color && color("cube") == tinted, "Undo must restore the recolored item");
    input(KeyDown{Key::y, {.control = true}}, CommandSource::keyboard);
    require(color("light") == tinted, "Redo must copy the color again");

    executions = app.executions;
    input(PointerDown{{1}, swatch()});
    input(PointerMove{{1}, row("sphere")});
    require(droppable() == except({"cube", "light"}), "A row that already has the dragged color must not be droppable");
    input(KeyDown{Key::escape}, CommandSource::keyboard);
    require(!app.dragging_color() && !app.color_target() && !preview() && app.executions == executions &&
                droppable().empty(),
            "Escape must cancel without a command and remove the droppable borders");
    input(PointerUp{{1}, row("sphere")});
    require(app.executions == executions && app.state.menu == OpenMenu::none && color("sphere") == default_color,
            "The release after cancellation must neither copy nor open the panel");
    input(PointerDown{{1}, swatch()});
    input(PointerMove{{1}, row("sphere")});
    input(KeyDown{Key::tab}, CommandSource::keyboard);
    require(!app.dragging_color() && !preview() && !app.focused_on("display-color"),
            "Tab must cancel the drag and still move focus");
    input(PointerUp{{1}, row("sphere")});
    input(PointerDown{{1}, swatch()});
    input(PointerMove{{1}, row("sphere")});
    input(PointerCancel{{1}});
    require(!app.dragging_color() && !preview() && color("sphere") == default_color,
            "PointerCancel must cancel without copying");
    input(PointerDown{{1}, swatch()});
    input(PointerMove{{1}, row("cube")});
    input(PointerUp{{1}, row("cube")});
    require(app.executions == executions && !preview() && app.state.menu == OpenMenu::none,
            "Dropping where nothing would change must request nothing");
    input(PointerDown{{1}, swatch()});
    input(PointerMove{{1}, row("scene")});
    require(app.color_target() == "scene", "Scene keeps a Display color and must accept drops");
    input(PointerUp{{1}, app.view.center("dock-stack-right-list")});
    require(app.executions == executions && color("scene") == default_color && !preview(),
            "Releasing outside the Hierarchy must cancel");

    // An ordinary click still opens the panel, and the open panel's trigger does not drag.
    input(PointerDown{{1}, swatch()});
    input(PointerUp{{1}, swatch()});
    require(app.state.menu == OpenMenu::color && app.executions == executions + 1,
            "A click without travel must still open the panel");
    input(KeyDown{Key::escape}, CommandSource::keyboard);
    require(app.state.menu == OpenMenu::none, "Escape must close the panel");
    app.action("sections-tab-general");
    require(!app.view.tree->find("display-color"), "The General tab presents no Display color source");

    const auto rejected = app.copy_color("cube", "cube");
    require(rejected.status != CommandOutcomeStatus::success && rejected.diagnostics.front().code == "item_color",
            "item.color must reject copying an item's color onto itself");
}
void multiple_selection_smoke() {
    App app;
    std::chrono::microseconds time{};
    using Keys = std::vector<std::string>;
    auto input = [&](auto event, CommandSource source = CommandSource::pointer) { app.input({++time, event}, source); };
    const auto click = [&](const char* id, Modifiers modifiers = {}) {
        const auto point = app.view.center(std::string("hierarchy-item-") + id);
        input(PointerDown{{1}, point, PointerButton::primary, modifiers});
        input(PointerUp{{1}, point, PointerButton::primary, modifiers});
    };
    const auto key = [&](Key pressed, Modifiers modifiers = {}) {
        input(KeyDown{pressed, modifiers}, CommandSource::keyboard);
    };
    const auto keys = [&] { return app.state.selection.keys; };
    const auto item = [&](std::string_view id) -> const Item& {
        const auto& items = app.state.items;
        return *std::find_if(items.begin(), items.end(), [&](const Item& item) { return item.id == id; });
    };
    const auto marked = [&](const char* id) {
        return app.observed(std::string("hierarchy-item-") + id).selected == true;
    };
    require(app.observed("hierarchy").multiselectable == true && keys() == Keys{"cube"} &&
                app.observed_name("selected") == "Selected: cube",
            "The Hierarchy must be a multiselectable tree that starts with Cube");

    click("sphere", {.control = true});
    require(keys() == Keys{"cube", "sphere"} && app.state.selected == "sphere" && marked("cube") && marked("sphere") &&
                app.observed_name("selected") == "Selected: sphere +1",
            "Control+click must add the row and show it in the Inspector");
    click("camera", {.shift = true});
    require(keys() == Keys{"sphere", "light", "camera"} && app.state.selected == "camera" && !marked("cube"),
            "Shift+click must select the range from the anchor instead");
    click("cube", {.shift = true, .control = true});
    require(keys() == Keys{"cube", "sphere", "light", "camera"} && app.state.selected == "cube",
            "Control+Shift+click must add the range from the anchor");
    click("camera", {.control = true});
    require(keys() == Keys{"cube", "sphere", "light"} && app.state.selected == "cube" && !marked("camera"),
            "Control+click must remove a selected row and keep the shown item");
    const auto selected_row = app.view.styles[app.view.tree->find("hierarchy-item-sphere")->index];
    require(selected_row.background == app.view.styles[app.view.tree->find("hierarchy-item-light")->index].background &&
                selected_row.background !=
                    app.view.styles[app.view.tree->find("hierarchy-item-camera")->index].background,
            "Every selected row must share the selection appearance");

    // Enabled and Reset apply to every selected item as one history entry each.
    const auto history = app.state.history.entries.size();
    app.action("enabled");
    require(!item("cube").enabled && !item("sphere").enabled && !item("light").enabled && item("camera").enabled &&
                app.state.history.entries.size() == history + 1,
            "Enabled must set every selected item to the opposite of the shown value");
    app.action("tool-reset");
    require(item("cube").enabled && item("sphere").enabled && item("light").enabled &&
                app.state.history.entries.size() == history + 2,
            "Reset must restore every selected item");
    click("camera");
    require(keys() == Keys{"camera"} && app.state.selected == "camera", "A plain click must select only the row");
    app.action("tool-undo");
    require(!item("sphere").enabled && keys() == Keys{"cube", "sphere", "light"} && app.state.selected == "cube",
            "Undo must restore every item the edit changed and its selection");
    app.action("tool-undo");
    require(item("cube").enabled && item("sphere").enabled && item("light").enabled,
            "Undoing the bulk Enabled edit must restore every item at once");

    app.action("selected");
    require(keys() == Keys{"cube", "sphere", "light"}, "Selected must keep the multiple selection");
    click("light");
    click("light", {.control = true});
    require(keys() == Keys{"light"} && app.state.selected == "light",
            "Control+click on the only selected row must keep it, because the Inspector shows an item");

    app.focus_id("hierarchy-item-sphere");
    input(Activate{}, CommandSource::keyboard);
    require(keys() == Keys{"sphere"}, "Enter/Space must select only the focused row");
    key(Key::down, {.shift = true});
    require(keys() == Keys{"sphere", "light"} && app.state.selected == "light" &&
                app.focused_on("hierarchy-item-light"),
            "Shift+Down must move focus and extend the selection to it");
    key(Key::down, {.shift = true});
    key(Key::up, {.shift = true});
    require(keys() == Keys{"sphere", "light"} && app.focused_on("hierarchy-item-light"),
            "Shift+Up must shrink the range back toward the anchor");
    const auto executions = app.executions;
    key(Key::down);
    require(keys() == Keys{"sphere", "light"} && app.focused_on("hierarchy-item-camera") &&
                app.executions == executions,
            "A plain arrow must move focus without changing the selection");
    key(Key::space, {.control = true});
    require(keys() == Keys{"sphere", "light", "camera"} && app.state.selected == "camera" &&
                app.state.selection.anchor == "camera",
            "Control+Space must toggle the focused row and anchor it");
    key(Key::down);
    key(Key::space, {.shift = true});
    require(keys() == Keys{"camera", "extra0"} && app.state.selected == "extra0",
            "Shift+Space must select the range from the anchor to the focused row");
    key(Key::home, {.shift = true});
    require(keys() == Keys{"scene", "cube", "sphere", "light", "camera"} && app.focused_on("hierarchy-item-scene"),
            "Shift+Home must focus Scene and select up to it");
    key(Key::a, {.control = true});
    require(keys().size() == app.state.items.size() && app.state.selected == "scene",
            "Control+A must select every visible row and keep the shown item");

    // Collapsing Scene keeps hidden selected rows; a plain selection then replaces them.
    click("cube");
    click("sphere", {.control = true});
    app.action("hierarchy-toggle-scene");
    require(!app.state.expanded && keys() == Keys{"cube", "sphere"} && app.state.selected == "sphere",
            "Collapsing Scene must keep its selected children");
    app.focus_id("hierarchy-item-scene");
    key(Key::a, {.control = true});
    require(keys() == Keys{"scene", "cube", "sphere"}, "Control+A adds the visible rows and keeps hidden ones");
    input(Activate{}, CommandSource::keyboard);
    require(keys() == Keys{"scene"} && app.state.selected == "scene", "Selecting Scene alone must drop hidden rows");
}
void sections_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto focused = [&](std::string_view id) { return app.view.focused == app.view.tree->find(id); };
    const auto& list = app.observed("sections-list");
    require(list.role == SemanticRole::tab_list && list.name == "Property sections",
            "Sections must expose a named tab list");
    const auto& general = app.observed("sections-tab-general");
    require(general.role == SemanticRole::tab && general.name == "General" && general.selected == true &&
                app.observed_checked("sections-tab-display") == false && app.view.tree->find("name") &&
                !app.view.tree->find("visibility"),
            "General must be selected and show only its properties");
    app.focus_id("selected");
    input(KeyDown{Key::tab});
    require(focused("sections-tab-general"), "Tab must enter the sections at the selected tab");
    input(KeyDown{Key::tab});
    require(focused("name"), "Tab must continue into the shown panel");
    input(KeyDown{Key::tab, {.shift = true}});
    require(focused("sections-tab-general"), "Shift+Tab must return to the selected tab");
    // A window sends Tab as logical input; from a text or numeric field it moves one control, as the key does.
    for (const auto* field : {"name", "scale", "position-x", "position-z"}) {
        const auto after = [&](decltype(InputEvent::data) event) {
            app.focus_id(field);
            input(std::move(event));
            return app.focused_id();
        };
        require(after(FocusNext{}) == after(KeyDown{Key::tab}) &&
                    after(FocusPrevious{}) == after(KeyDown{Key::tab, {.shift = true}}),
                "Logical Tab from a field must move focus once");
    }
    app.focus_id("sections-tab-general");
    const auto indicator = [&](std::string_view id) {
        return app.view.styles[app.view.tree->find(id)->index].border_color;
    };
    const auto executions = app.executions;
    input(KeyDown{Key::right});
    require(app.state.section == "display" && app.executions == executions + 1 && focused("sections-tab-display") &&
                app.observed_checked("sections-tab-display") == true && !app.view.tree->find("name") &&
                app.view.tree->find("visibility") && app.view.tree->find("shadows"),
            "Right must select Display through one command and replace the panel");
    require(indicator("sections-tab-display") != indicator("sections-tab-general"),
            "Only the selected tab shows its indicator");
    input(KeyDown{Key::tab});
    require(focused("visibility-option-inherited"), "Tab must reach the Display panel");
    app.focus_id("sections-tab-display");
    input(KeyDown{Key::right});
    require(app.state.section == "items" && focused("sections-tab-items"), "Right must select Items after Display");
    input(KeyDown{Key::right});
    require(app.state.section == "general" && focused("sections-tab-general"), "Right must wrap from Items to General");
    input(KeyDown{Key::left});
    require(app.state.section == "items", "Left must wrap from General to Items");
    input(KeyDown{Key::left});
    require(app.state.section == "display", "Left must select Display before Items");
    input(KeyDown{Key::down});
    require(focused("visibility-option-inherited") && app.state.section == "display",
            "Down must leave the tabs into the panel without selecting");
    const auto point = app.view.reachable("sections-tab-general");
    input(PointerDown{{1}, point}, CommandSource::pointer);
    input(PointerUp{{1}, point}, CommandSource::pointer);
    require(app.state.section == "general" && focused("sections-tab-general"),
            "A pointer press must focus and select a tab");
    app.action("sections-tab-display");
    app.action("hierarchy-item-sphere");
    require(app.state.section == "display" && app.view.tree->find("visibility"),
            "The shown section must survive item selection");
    app.focus_id("visibility-option-inherited");
    app.action("tool-rename");
    require(app.state.section == "general" && focused("name"), "Rename must show General and focus the name editor");
}
void items_grid_smoke() {
    App app;
    std::chrono::microseconds time{};
    const auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, std::move(event)}, source);
    };
    const auto click = [&](std::string_view id) {
        const auto point = app.view.reachable(id);
        input(PointerDown{{1}, point}, CommandSource::pointer);
        input(PointerUp{{1}, point}, CommandSource::pointer);
    };
    const auto cube = ui::table_cell_id("items", "cube", "name");
    const auto sphere = ui::table_cell_id("items", "sphere", "enabled");
    click("sections-tab-items");
    require(app.observed("items").role == SemanticRole::tree_table && app.observed("items").multiselectable == true &&
                app.observed("items-column-name").role == SemanticRole::column_header &&
                app.observed(cube).name == "Name" && app.observed(cube).value == "Cube" &&
                app.observed(ui::table_cell_id("items", "cube", "purpose")).value == "Default" &&
                app.observed(ui::table_cell_id("items", "cube", "scale")).value == "1",
            "Items must expose the editable name, the purpose and the accepted read-only scale");
    require(app.observed("items-item-scene").role == SemanticRole::tree_item &&
                app.observed("items-item-scene").expanded == true && app.observed("items-item-cube").selected == true &&
                app.observed("items-item-sphere").selected == false,
            "Item rows must be tree items sharing the Hierarchy's selection and Scene's disclosure");
    input(KeyDown{Key::tab});
    require(app.focused_on("items-item-scene"), "Tab must enter the Scene row");
    input(KeyDown{Key::left});
    require(!app.state.expanded && app.observed("items-item-scene").expanded == false &&
                app.observed("hierarchy-item-scene").expanded == false && app.focused_on("items-item-scene"),
            "Left must collapse Scene in both views and keep focus on its row");
    input(KeyDown{Key::right});
    require(app.state.expanded && app.observed("items-item-scene").expanded == true, "Right must expand Scene again");
    input(KeyDown{Key::right});
    require(app.focused_on("items-item-cube"), "Right on the open Scene must enter its first child");
    input(KeyDown{Key::down});
    input(Activate{});
    require(app.focused_on("items-item-sphere") && app.state.selected == "sphere" &&
                app.observed("items-item-sphere").selected == true &&
                app.observed("hierarchy-item-sphere").selected == true,
            "Activating a row must select its item in both views");
    input(KeyDown{Key::up});
    input(KeyDown{Key::tab});
    require(app.focused_on(cube), "Tab must move from a row to its name cell");
    input(Activate{});
    require(app.focused_on("name") && app.observed("name").value == "Cube" && !app.observed(cube).focusable,
            "Activating the cell must focus its editor without leaving an extra Tab stop");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"Renamed cube"});
    input(KeyDown{Key::enter});
    require(app.focused_on(cube) && app.observed(cube).value == "Renamed cube" &&
                app.observed_name("hierarchy-item-cube") == "Renamed cube" && app.state.history.cursor == 1,
            "Name edits must update both views and Enter must return focus to the cell");
    const bool was_enabled = app.observed_checked("items-enabled-sphere").value();
    click("items-enabled-sphere");
    require(app.observed_checked("items-enabled-sphere") != was_enabled &&
                app.observed(sphere).value == (was_enabled ? "Off" : "On") && app.state.selected == "cube" &&
                app.state.history.cursor == 2,
            "Clicking the checkbox must edit only the addressed item and record one undoable change");
    input(KeyDown{Key::z, {.control = true}});
    require(app.observed_checked("items-enabled-sphere") == was_enabled && app.state.history.cursor == 1,
            "Undo must restore the edited checkbox");
    input(KeyDown{Key::z, {.control = true}});
    require(app.observed(cube).value == "Cube" && app.observed_name("hierarchy-item-cube") == "Cube",
            "Undo must restore the name in the grid and hierarchy");
    input(KeyDown{Key::y, {.control = true}});
    require(app.observed(cube).value == "Renamed cube", "Redo must restore the name edit");
    click(ui::table_cell_id("items", "light", "purpose"));
    require(app.state.selected == "light" && app.focused_on("items-item-light") &&
                app.observed("hierarchy-item-light").selected == true,
            "Clicking a read-only cell must focus and select its row");

    const auto grid = app.view.center("items");
    input(Scroll{grid, {0, 1000}}, CommandSource::pointer);
    require(app.view.box("items").scroll->offset.y > 0, "Wheel input must scroll the grid independently");
    const auto last = ui::table_cell_id("items", app.state.items.back().id, "name");
    click(last);
    require(app.focused_on("name") && app.state.selected == app.state.items.back().id,
            "A scrolled cell must still edit its own row");
}
// The header tools' Separator spans the toolbar between the menu trigger and Rename, and the help's
// Separator spans the Inspector column below the card; neither takes hits, focus or a name.
void separator_checks(const App& app) {
    const auto same = [](float a, float b) { return std::abs(a - b) < 1e-3f; };
    const auto tools = app.view.box("item-tools").border_box;
    const auto actions = app.view.box("actions").border_box;
    const auto bar = app.view.box("tools-separator").border_box;
    const auto rename = app.view.box("tool-rename").border_box;
    require(same(bar.size.width, 1) && same(bar.origin.y, tools.origin.y) && same(bar.size.height, tools.size.height) &&
                same(actions.size.height, tools.size.height) &&
                same(bar.origin.x, actions.origin.x + actions.size.width + 4) &&
                same(rename.origin.x, bar.origin.x + 1 + 4),
            "The tools Separator must span the toolbar between the menu trigger and Rename");
    const auto card = app.view.box("item-card").border_box;
    const auto rule = app.view.box("help-separator").border_box;
    const auto help = app.view.box("help").border_box;
    require(same(rule.size.height, 1) && same(rule.origin.x, card.origin.x) && same(rule.size.width, card.size.width) &&
                same(rule.origin.y, card.origin.y + card.size.height + 12) &&
                same(help.origin.y, rule.origin.y + 1 + 12),
            "The help Separator must span the Inspector column between the card and the help");
    for (const auto* id : {"tools-separator", "help-separator"}) {
        const auto& entry = app.observed(id);
        require(entry.role == SemanticRole::separator && entry.name.empty() && entry.actions.empty() &&
                    !entry.focusable,
                "A Separator must expose an unnamed separator without actions or focus");
        const auto box = app.view.box(id).border_box;
        const Point middle{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
        require(take(hit_test(app.view.hit(), middle)).target != app.view.tree->find(id),
                "A Separator must not take pointer hits");
    }
    require(app.view.inspection.semantics.nodes[app.observed("tools-separator").parent].id == "item-tools" &&
                std::none_of(app.view.inspection.diagnostics.begin(), app.view.inspection.diagnostics.end(),
                             [](const Diagnostic& diagnostic) { return diagnostic.code == "missing_name"; }),
            "The tools Separator must stay inside the toolbar without naming warnings");
}
void toolbar_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto focused = [&](std::string_view id) { return app.view.focused == app.view.tree->find(id); };
    const auto& tools = app.observed("item-tools");
    require(tools.role == SemanticRole::toolbar && tools.name == "Item tools" && tools.actions.empty() &&
                app.observed("tool-reset").role == SemanticRole::button &&
                app.view.inspection.semantics.nodes[app.observed("tool-reset").parent].id == "item-tools",
            "The header must expose a named toolbar of ordinary buttons");
    separator_checks(app);
    app.focus_id("hierarchy-item-scene");
    input(KeyDown{Key::tab, {.shift = true}});
    require(focused("search"), "Shift+Tab from the Hierarchy must reach the search box above it");
    input(KeyDown{Key::tab, {.shift = true}});
    require(focused("dock-stack-left-close"), "Shift+Tab from the search box must reach the panel's close button");
    input(KeyDown{Key::tab, {.shift = true}});
    require(focused("dock-stack-left-tab-hierarchy"),
            "Shift+Tab from the close button must reach the Hierarchy panel tab");
    input(KeyDown{Key::tab, {.shift = true}});
    require(focused("actions"), "Shift+Tab must enter the toolbar at its first control");
    input(KeyDown{Key::tab});
    require(focused("dock-stack-left-tab-hierarchy"), "Tab must leave the toolbar after one stop");
    input(KeyDown{Key::tab});
    input(KeyDown{Key::tab});
    require(focused("search"), "Tab must continue from the panel tab past its close button into the search box");
    input(KeyDown{Key::tab});
    require(focused("hierarchy-item-scene"), "Tab must continue from the search box into the Hierarchy");
    app.focus_id("actions");
    const auto executions = app.executions;
    input(KeyDown{Key::right});
    require(focused("tool-rename") && app.executions == executions && app.state.menu == OpenMenu::none,
            "Right must move to Rename without running a command");
    input(KeyDown{Key::right});
    input(KeyDown{Key::right});
    require(focused("actions") && app.executions == executions, "Right must wrap to the first tool");
    input(KeyDown{Key::left});
    require(focused("tool-reset"), "Left must wrap to the last tool");
    input(KeyDown{Key::home});
    require(focused("actions"), "Home must reach the first tool");
    input(KeyDown{Key::end});
    require(focused("tool-reset"), "End must reach the last tool");

    const auto name = app.state.item().name;
    app.action("enabled");
    app.action("amount");
    app.focus_id("scale");
    for (int step = 0; step < 5; ++step) input(KeyDown{Key::up});
    app.action("sections-tab-display");
    app.action("visibility-option-hidden");
    app.action("shadows");
    const auto edited = app.state.item();
    require(!edited.enabled && edited.amount == 55 && edited.scale == 1.5 && edited.visibility == "hidden" &&
                !edited.shadows,
            "Reset fixture must change every property");
    app.focus_id("tool-reset");
    const auto before_reset = app.executions;
    input(Activate{});
    const auto reset = app.state.item();
    require(app.executions == before_reset + 1 && reset.name == name && reset.enabled && reset.amount == 50 &&
                reset.scale == 1 && reset.scale_draft.text == "1" &&
                reset.scale_draft.revision == edited.scale_draft.revision + 1 && reset.visibility == "inherited" &&
                reset.shadows && focused("tool-reset"),
            "Reset must restore every property except the name through one command");
    app.action("shadows");
    app.action("hierarchy-item-sphere");
    app.action("shadows");
    const auto point = app.view.reachable("tool-reset");
    input(PointerDown{{1}, point}, CommandSource::pointer);
    input(PointerUp{{1}, point}, CommandSource::pointer);
    require(app.state.item().shadows, "A pointer press must reset the selected item");
    app.action("hierarchy-item-cube");
    require(!app.state.item().shadows, "Reset must leave other items unchanged");
    app.focus_id("tool-rename");
    input(Activate{});
    require(app.state.section == "general" && focused("name") && app.state.menu == OpenMenu::none,
            "The toolbar Rename shares the menu command");
    app.focus_id("actions");
    input(Activate{});
    require(app.state.menu == OpenMenu::actions, "The menu trigger keeps its command inside the toolbar");
}
void menu_bar_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto focused = [&](std::string_view id) { return app.focused_on(id); };
    const auto click = [&](std::string_view id) {
        const auto point = app.view.reachable(id);
        input(PointerDown{{1}, point}, CommandSource::pointer);
        input(PointerUp{{1}, point}, CommandSource::pointer);
    };
    const auto open = [&](std::string_view key) {
        return app.state.menu == OpenMenu::bar && app.state.bar_menu == key &&
               app.observed("menubar-" + std::string(key)).expanded == true;
    };
    const auto& bar = app.observed("menubar");
    require(bar.role == SemanticRole::menu_bar && bar.name == "Application menu" && bar.actions.empty() &&
                app.observed("menubar-edit").role == SemanticRole::button &&
                app.observed("menubar-edit").expanded == false &&
                app.view.inspection.semantics.nodes[app.observed("menubar-help").parent].id == "menubar",
            "The window must expose a named menu bar of collapsed menu triggers");
    const auto top = app.view.box("menubar").border_box;
    require(top == Rect{{0, 0}, {960, menu_bar_height}} && app.viewport == default_viewport &&
                app.view.box("heading").border_box.origin.y >= menu_bar_height + 12,
            "The menu bar must span the window's top edge above the header");

    // Keyboard: F10 enters the bar, Left/Right move between triggers and Down opens a menu.
    app.focus_id("hierarchy-item-cube");
    const auto executions = app.executions;
    input(KeyDown{Key::f10});
    require(focused("menubar-edit") && app.state.menu == OpenMenu::none && app.executions == executions,
            "F10 must focus the first trigger without opening its menu");
    input(KeyDown{Key::right});
    input(KeyDown{Key::left});
    require(focused("menubar-edit"), "Left and Right must move between the triggers");
    input(KeyDown{Key::down});
    require(open("edit") && focused("menubar-edit-menu-item-hierarchy.select_all") &&
                !app.observed("menubar-edit-menu-item-edit.undo").enabled &&
                app.observed("menubar-edit-menu").name == "Edit",
            "Down must open Edit at its first enabled command; Undo follows its command state");
    input(KeyDown{Key::right});
    require(open("item") && focused("menubar-item-menu-item-item.rename"), "Right must switch to the Item menu");
    input(KeyDown{Key::left});
    input(KeyDown{Key::left});
    require(open("help") && focused("menubar-help-menu-item-help.items"), "Left must wrap to the Help menu");
    input(KeyDown{Key::right});
    input(KeyDown{Key::down});
    require(open("edit") && focused("menubar-edit-menu-item-hierarchy.select_all"),
            "Down must skip the disabled Clear search and wrap within the menu");
    input(KeyDown{Key::escape});
    require(app.state.menu == OpenMenu::none && focused("menubar-edit"), "Escape must close back to the trigger");
    input(KeyDown{Key::escape});
    require(focused("hierarchy-item-cube"), "Escape on a trigger must return to the Hierarchy row");

    // A command closes the menu and returns focus to where it was.
    const auto commands = app.executions;
    input(KeyDown{Key::f10});
    input(KeyDown{Key::right});
    input(KeyDown{Key::down});
    input(KeyDown{Key::down});
    require(focused("menubar-item-menu-item-item.enabled"), "Down must move to Toggle enabled");
    input(Activate{}); // Unshifted Return outside an editor, as the Windows host sends it.
    require(!app.state.item().enabled && app.state.menu == OpenMenu::none && focused("hierarchy-item-cube") &&
                app.executions == commands + 2 && app.state.history.can_undo(),
            "Activate must run the command once, close the menu and return to the Hierarchy row");
    input(KeyDown{Key::f10});
    input(KeyDown{Key::down});
    require(focused("menubar-edit-menu-item-edit.undo"), "Undo must become the first enabled Edit command");
    input(Activate{}, CommandSource::gamepad);
    require(app.state.item().enabled && focused("hierarchy-item-cube"), "Edit > Undo must restore the item");
    input(KeyDown{Key::f10});
    input(KeyDown{Key::down});
    input(KeyDown{Key::tab});
    require(app.state.menu == OpenMenu::none && focused("actions"),
            "Tab must close the menu and continue after the bar");

    // Pointer: a trigger click opens, hovering another trigger switches, and an item click runs.
    app.focus_id("hierarchy-item-cube");
    click("menubar-view");
    require(open("view") && focused("menubar-view-menu-item-section.general"),
            "A trigger click must open its menu at its first command");
    input(PointerMove{{1}, app.view.center("menubar-help")}, CommandSource::pointer);
    require(open("help"), "Hovering another trigger must switch menus");
    input(PointerMove{{1}, app.view.center("menubar-help-menu-item-help.editing")}, CommandSource::pointer);
    require(focused("menubar-help-menu-item-help.editing"), "Hovering a command must focus it");
    click("menubar-help-menu-item-help.editing");
    require(app.state.help_open.contains("editing") && app.state.menu == OpenMenu::none &&
                focused("hierarchy-item-cube"),
            "Clicking a command must run it and return focus to the Hierarchy row");
    const auto before = app.executions;
    click("menubar-view");
    click("menubar-view");
    require(app.state.menu == OpenMenu::none && app.executions == before + 2,
            "A press on the open trigger closes it through its command");
    click("menubar-view");
    const auto outside = app.view.reachable("tool-reset");
    input(PointerDown{{1}, outside}, CommandSource::pointer);
    input(PointerUp{{1}, outside}, CommandSource::pointer);
    require(app.state.menu == OpenMenu::none && app.executions == before + 4 && focused("hierarchy-item-cube"),
            "An outside press must close through the trigger's command without clicking through to Reset");

    // Submenus: View > Panels opens beside its item on hover, Right or Activate, and Left or Escape closes it.
    const std::string panels = "menubar-view-menu-item-submenu.panels";
    const auto submenu_open = [&] {
        return open("view") && app.state.bar_submenu == "submenu.panels" && app.observed(panels).expanded == true;
    };
    click("menubar-view");
    input(PointerMove{{1}, app.view.center(panels)}, CommandSource::pointer);
    const auto item = app.view.box(panels).border_box;
    require(submenu_open() && focused(panels) && app.observed(panels + "-menu").name == "Panels" &&
                app.observed(panels).name == "Panels" &&
                app.view.box(panels + "-menu").border_box.origin ==
                    Point{item.origin.x + item.size.width, item.origin.y},
            "Hovering Panels must show its submenu beside it and keep focus on the item");
    input(PointerMove{{1}, app.view.center("menubar-view-menu-item-dock.reset")}, CommandSource::pointer);
    require(open("view") && !submenu_open() && focused(panels),
            "Hovering the disabled Reset panel layout must close the submenu without taking focus");
    input(KeyDown{Key::right});
    require(submenu_open() && focused(panels + "-menu-item-dock.show.hierarchy"),
            "Right must open Panels at its first command");
    input(KeyDown{Key::left});
    require(open("view") && !submenu_open() && focused(panels), "Left must close the submenu back to its item");
    input(Activate{});
    require(submenu_open() && focused(panels + "-menu-item-dock.show.hierarchy"), "Activate must open Panels");
    input(KeyDown{Key::escape});
    require(open("view") && !submenu_open() && focused(panels), "Escape must close only the submenu");
    input(KeyDown{Key::right});
    input(KeyDown{Key::down});
    const auto runs = app.executions;
    input(Activate{});
    require(app.state.menu == OpenMenu::none && app.state.bar_submenu.empty() && focused("hierarchy-item-cube") &&
                app.executions == runs + 1,
            "A submenu command must run once, close every menu and return focus to the Hierarchy row");
    input(KeyDown{Key::p, {.shift = true, .control = true}});
    require(app.state.palette, "The palette must open once the menu is closed");
    require(!app.observed("menubar-edit").enabled, "The palette's Modal must block the menu bar");
    input(KeyDown{Key::escape});
    click("menubar-item");
    click("menubar-item-menu-item-item.rename");
    require(app.state.menu == OpenMenu::none && app.state.section == "general" && focused("name"),
            "Item > Rename must focus the name editor like the toolbar's Rename");

    // The bar fits the smallest supported window.
    app.resize({492, 360 + status_bar_height});
    require(app.view.box("menubar").border_box.size.width == 492 && app.view.reachable("menubar-help").x < 492,
            "Every trigger must stay reachable in the smallest window");
    std::cout << "Inspector menu bar: projection, F10, triggers, switching, commands, dismissal, pointer, submenu and "
                 "narrow window passed.\n";
}
void placement_smoke() {
    App app;
    // Leave room below the card for every General row.
    app.resize({960, 540 + status_bar_height});
    const auto spans = [&](const char* when) {
        const auto grid = app.view.box("properties").content_box();
        const auto hint = app.view.box("position-hint").border_box;
        const auto scale = app.view.box("scale").border_box;
        const auto name = app.view.box("name").border_box;
        // Starts in the label column and ends with the control column.
        require(hint.origin.x == grid.origin.x && name.origin.x > grid.origin.x &&
                    hint.origin.x + hint.size.width == name.origin.x + name.size.width &&
                    hint.origin.y >= scale.origin.y + scale.size.height + 12,
                when);
    };
    spans("The Scale hint must span the label and control columns in its own row");
    // In the narrow window the grid is below 360 units wide, so each caption sits above its control.
    app.resize({492, 540 + status_bar_height});
    {
        const auto grid = app.view.box("properties").content_box();
        const auto caption = app.view.box("name-caption").border_box;
        const auto name = app.view.box("name").border_box;
        const auto hint = app.view.box("position-hint").border_box;
        require(grid.size.width < 360 && caption.origin.x == grid.origin.x && name.origin.x == grid.origin.x &&
                    name.size.width == grid.size.width && name.origin.y == caption.origin.y + caption.size.height + 6 &&
                    hint.origin.x == grid.origin.x && hint.size.width == grid.size.width,
                "The narrow Inspector must stack each caption above its control across the pane");
    }
    // The switch follows the docked Inspector's own width, not the window's: dragging the panes' splitter right
    // stacks the rows and dragging it back restores the columns, keeping the selection and its values.
    app.resize({960, 540 + status_bar_height});
    std::chrono::microseconds time{};
    const auto drag = [&](float distance) {
        const auto at = app.view.center("dock-split-main-handle");
        app.input({++time, PointerDown{{1}, at}}, CommandSource::pointer);
        app.input({++time, PointerMove{{1}, {at.x + distance, at.y}}}, CommandSource::pointer);
        app.input({++time, PointerUp{{1}, {at.x + distance, at.y}}}, CommandSource::pointer);
    };
    const auto stacked = [&] {
        const auto grid = app.view.box("properties").content_box();
        return app.view.box("name").border_box.origin.x == grid.origin.x && grid.size.width < 360;
    };
    const auto item_before = app.state.item();
    require(!stacked(), "The 960-unit window's Inspector must keep its caption column");
    drag(480);
    require(app.viewport.width == 960 && stacked() && app.state.item() == item_before && app.state.selected == "cube",
            "A docked Inspector narrowed by its splitter must stack its rows at the same window width");
    drag(-480);
    require(!stacked() && app.view.box("properties").content_box().size.width >= 360,
            "Widening the docked Inspector must restore the caption column");
    app.resize({960, 540 + status_bar_height});
    require(!app.view.tree->find("modified-badge"), "An item at its reset values must show no Modified badge");
    const auto card = app.view.box("item-card").border_box;
    const auto selected = app.view.box("selected").border_box;
    const auto sections = app.view.box("sections").border_box;
    const auto glyphless = [&] {
        auto paint = app.view.paint;
        std::erase_if(paint.commands,
                      [](const auto& command) { return std::holds_alternative<DrawGlyphRun>(command); });
        return paint;
    };
    CpuFrameCapture frames;
    const auto plain_paint = glyphless();
    const auto plain = take(frames.capture({0, app.viewport, 1, take(capture_extent(app.viewport, 1)), &plain_paint}));
    app.action("enabled");
    const auto& placed = app.view.box("item-card");
    const auto badge = app.view.box("modified-badge").border_box;
    const auto padding = placed.padding_box();
    require(placed.border_box == card && app.view.box("selected").border_box == selected &&
                app.view.box("sections").border_box == sections,
            "The absolute badge must not move the card or its flow content");
    require(badge.origin.y == padding.origin.y - 9 &&
                badge.origin.x + badge.size.width == padding.origin.x + padding.size.width - 12 &&
                badge.origin.y < card.origin.y && badge.origin.y + badge.size.height <= selected.origin.y,
            "The badge must straddle the card's top edge at its trailing offset without covering Selected");
    const auto paint = glyphless();
    const auto image = take(frames.capture({0, app.viewport, 1, take(capture_extent(app.viewport, 1)), &paint}));
    const auto pixel = [](const CapturedImage& from, float x, float y) {
        const auto at = (std::size_t(y) * from.extent.width + std::size_t(x)) * 4;
        return std::array<std::uint8_t, 4>{from.pixels[at], from.pixels[at + 1], from.pixels[at + 2],
                                           from.pixels[at + 3]};
    };
    const Point edge{badge.origin.x + 3, card.origin.y};
    const Point inside{badge.origin.x + 3, badge.origin.y + badge.size.height / 2};
    require(pixel(image, edge.x, edge.y) == pixel(image, inside.x, inside.y) &&
                pixel(image, edge.x, edge.y) != pixel(plain, edge.x, edge.y),
            "The later badge must paint over the card border it straddles");
    require(take(hit_test(app.view.hit(), {edge.x, edge.y + 1})).target == app.view.tree->find("modified-badge"),
            "Pointer hits on the badge must reach the badge, not the card below");
    app.action("hierarchy-item-sphere");
    require(!app.view.tree->find("modified-badge"), "The badge must follow the selected item's own values");
    app.action("hierarchy-item-cube");
    require(app.view.tree->find("modified-badge").has_value(), "The badge must return with the modified item");
    app.action("tool-reset");
    require(!app.view.tree->find("modified-badge") && app.view.box("item-card").border_box == card,
            "Reset must clear the badge without moving the card");
}
// The selected Hierarchy row is raised above its siblings and the focused row above it; compares actual pixels
// with the same view painted with every z_index cleared.
void stacking_smoke() {
    App app;
    const auto style = [&](std::string_view id) -> const ResolvedStyle& {
        return app.view.styles[app.view.tree->find(id)->index];
    };
    const auto cube = app.view.box("hierarchy-item-cube").border_box;
    const auto sphere = app.view.box("hierarchy-item-sphere").border_box;
    require(app.state.selected == "cube" && style("hierarchy-item-cube").z_index == 1 &&
                style("hierarchy-item-sphere").z_index == 0 && style("hierarchy-item-cube").box_shadow &&
                sphere.origin.y - (cube.origin.y + cube.size.height) == 4,
            "The selected row must be raised with an elevation shadow above a 4-unit gap");
    CpuFrameCapture frames;
    const auto capture = [&](StyleView styles) {
        auto paint = take(build_paint_list({app.view.tree, styles, app.view.layout, &app.text}));
        std::erase_if(paint.commands,
                      [](const auto& command) { return std::holds_alternative<DrawGlyphRun>(command); });
        return take(frames.capture({0, app.viewport, 1, take(capture_extent(app.viewport, 1)), &paint}));
    };
    const auto flat = [&] {
        std::vector<ResolvedStyle> styles(app.view.styles.begin(), app.view.styles.end());
        for (auto& entry : styles) entry.z_index = 0;
        return styles;
    };
    // Counts differing pixels between two captures inside a logical band.
    const auto changes = [](const CapturedImage& a, const CapturedImage& b, const Rect& band) {
        std::size_t result = 0;
        for (unsigned y = unsigned(band.origin.y); y < unsigned(band.origin.y + band.size.height); ++y)
            for (unsigned x = unsigned(band.origin.x); x < unsigned(band.origin.x + band.size.width); ++x) {
                const auto at = (std::size_t(y) * a.extent.width + x) * 4;
                if (a.pixels[at] != b.pixels[at] || a.pixels[at + 1] != b.pixels[at + 1] ||
                    a.pixels[at + 2] != b.pixels[at + 2])
                    ++result;
            }
        return result;
    };
    const Rect overlap{{sphere.origin.x + 8, sphere.origin.y}, {sphere.size.width - 16, 4}};
    const Rect body{{sphere.origin.x + 8, sphere.origin.y + 6}, {sphere.size.width - 16, sphere.size.height - 12}};
    const Point covered{sphere.origin.x + sphere.size.width / 2, sphere.origin.y + 1};
    const auto hovered_layout = *app.view.layout;
    app.input({0us, PointerMove{{1}, covered}}, CommandSource::pointer);
    require(*app.view.layout == hovered_layout && style("hierarchy-item-sphere").background == Color{.9f, .94f, 1, 1} &&
                take(hit_test(app.view.hit(), covered)).target == app.view.tree->find("hierarchy-item-sphere"),
            "Raising a row must not move rows or steal hits from the hovered row beneath its shadow");
    auto raised = capture(app.view.styles);
    auto lowered = capture(flat());
    require(changes(raised, lowered, overlap) >= 32 && changes(raised, lowered, body) == 0,
            "The raised selection shadow must stay above the next row's hover fill, and only there");
    app.input({0us, PointerMove{{1}, app.view.center("actions")}}, CommandSource::pointer);
    app.focus_id("hierarchy-item-sphere");
    require(style("hierarchy-item-sphere").z_index == 2 && style("hierarchy-item-cube").z_index == 1,
            "The focused row must stack above the raised selection");
    raised = capture(app.view.styles);
    std::vector<ResolvedStyle> partial(app.view.styles.begin(), app.view.styles.end());
    partial[app.view.tree->find("hierarchy-item-sphere")->index].z_index = 0;
    lowered = capture(partial);
    const Rect ring{{sphere.origin.x + 8, sphere.origin.y - 3}, {sphere.size.width - 16, 3}};
    require(changes(raised, lowered, ring) >= 16,
            "The focus ring must paint above the selected row's shadow in the gap between them");
    app.action("hierarchy-item-sphere");
    require(style("hierarchy-item-sphere").z_index == 2 && style("hierarchy-item-cube").z_index == 0 &&
                !style("hierarchy-item-cube").box_shadow && style("hierarchy-item-sphere").box_shadow,
            "Elevation must follow the selection");
}
void notes_smoke() {
    using Kind = ImeStep::Kind;
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event) { app.input({++time, event}); };
    const auto notes = [&]() -> const TextEditState& { return app.state.item().notes; };
    const auto replace = [&](std::string text) {
        const auto& current = notes();
        require(
            app.try_text(TextField::notes, {current.owner, current.revision, TextEditSelection{0, current.text.size()}})
                        .status == CommandOutcomeStatus::success &&
                app.try_text(TextField::notes, {notes().owner, notes().revision, TextEditInsert{std::move(text)}})
                        .status == CommandOutcomeStatus::success,
            "Notes fixture edit failed");
    };
    const auto cube_notes = notes();
    const auto& initial = app.observed("notes");
    require(initial.role == SemanticRole::text_editor && initial.name == "Notes" &&
                initial.value == "Unit cube for layout checks.\nKeep it at the origin." &&
                initial.actions == std::vector<SemanticAction>{{"activate", "item.notes"}} &&
                cube_notes.lines == TextLines::multiple,
            "Notes must expose a named text editor with the item's multiple-line text");
    app.focus_id("position-z");
    input(KeyDown{Key::tab});
    require(app.focused_on("notes"), "Tab must reach Notes after Position");

    // Enter and Shift+Enter insert LF through the ordinary notes command.
    auto executions = app.executions;
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"abcdef"});
    input(KeyDown{Key::enter});
    input(kumihimo::TextInput{"x"});
    input(KeyDown{Key::enter, {.shift = true}});
    input(kumihimo::TextInput{"abcdef"});
    require(notes().text == "abcdef\nx\nabcdef" && notes().caret == 15 &&
                app.observed_value("notes") == "abcdef\nx\nabcdef" && app.executions == executions + 6 &&
                app.state.item().name.text == "Cube" && app.feedback.empty(),
            "Typing and Enter must edit only the notes, one command each");
    const auto [rows, origin] = *app.caret_layout(TextField::notes, notes().text);
    require(rows.lines.size() == 3 && app.view.box("notes-value").content_box().size.height == 3 * rows.line_height,
            "Each LF must present a row and grow the editor");

    // Up/Down keep the column where vertical movement began; Shift extends.
    input(KeyDown{Key::up});
    require(notes().anchor == 8 && notes().caret == 8, "Up from a long row must stop at the end of a short row");
    input(KeyDown{Key::up});
    require(notes().anchor == 6 && notes().caret == 6, "A second Up must return to the starting column");
    input(KeyDown{Key::down, {.shift = true}});
    input(KeyDown{Key::down, {.shift = true}});
    require(notes().anchor == 6 && notes().caret == 15, "Shift+Down must extend while keeping the goal column");
    input(KeyDown{Key::up});
    input(KeyDown{Key::up});
    input(KeyDown{Key::up});
    require(notes().caret == 6 && notes().anchor == 6, "Up on the first row must stay on that row");
    input(KeyDown{Key::left});
    input(KeyDown{Key::down});
    input(KeyDown{Key::down});
    require(notes().caret == 14, "Another edit must restart the goal column from the caret");

    // Home/End address the caret's row; Control+Home/End address the buffer.
    input(KeyDown{Key::home});
    require(notes().anchor == 9 && notes().caret == 9, "Home must move to the start of the caret's row");
    input(KeyDown{Key::end, {.shift = true}});
    require(notes().anchor == 9 && notes().caret == 15, "Shift+End must extend to the end of the row");
    input(KeyDown{Key::home, {.control = true}});
    require(notes().anchor == 0 && notes().caret == 0, "Control+Home must move to the buffer start");
    input(KeyDown{Key::end, {.shift = true, .control = true}});
    require(notes().anchor == 0 && notes().caret == 15, "Control+Shift+End must select to the buffer end");
    input(KeyDown{Key::backspace});
    require(notes().text.empty() && app.observed_value("notes").empty(), "Backspace must delete across lines");

    // Control moves and erases by word; Shift extends a word move.
    replace("alpha beta\ngamma");
    input(KeyDown{Key::left, {.control = true}});
    require(notes().anchor == 11 && notes().caret == 11, "Control+Left must move to the start of the word");
    input(KeyDown{Key::left, {.control = true}});
    require(notes().caret == 10, "Control+Left at a line start must step over the LF");
    input(KeyDown{Key::left, {.shift = true, .control = true}});
    require(notes().anchor == 10 && notes().caret == 6, "Control+Shift+Left must extend by word");
    executions = app.executions;
    input(KeyDown{Key::backspace, {.control = true}});
    require(notes().text == "alpha \ngamma" && notes().caret == 6, "Control+Backspace must erase the selection");
    input(KeyDown{Key::backspace, {.control = true}});
    require(notes().text == "\ngamma" && notes().caret == 0, "Control+Backspace must erase the preceding word");
    input(KeyDown{Key::delete_key, {.control = true}});
    input(KeyDown{Key::right, {.control = true}});
    require(notes().text == "gamma" && notes().caret == 5 && app.executions == executions + 4,
            "Control+Delete and Control+Right must erase and move by word, one command each");

    // A press places the caret at the nearest stop of the presented rows; a drag selects across rows,
    // and Shift+press extends. The caret and the selection paint only while the notes hold focus.
    replace("abcdef\nx\nabcdef");
    app.focus_id("position-z"); // Just above the notes, so both stay in view.
    const auto press = [&](auto event) { app.input({++time, event}, CommandSource::pointer); };
    const auto [presented, presented_at] = *app.caret_layout(TextField::notes, notes().text);
    const auto at = [&](std::size_t offset) {
        const auto caret = presented.caret(offset);
        return Point{presented_at.x + caret.origin.x + .4f, presented_at.y + caret.origin.y + caret.size.height / 2};
    };
    executions = app.executions;
    press(PointerDown{{1}, at(2)});
    require(app.focused_on("notes") && notes().anchor == 2 && notes().caret == 2 && app.text_cursor(at(2)),
            "A press must focus the notes and place the caret");
    press(PointerMove{{1}, at(12)});
    press(PointerUp{{1}, at(12)});
    require(notes().anchor == 2 && notes().caret == 12 && app.executions == executions + 2 && app.feedback.empty(),
            "A drag must select to the pointer's row, one command per changed selection");
    press(PointerDown{{1}, at(7), PointerButton::primary, {.shift = true}});
    press(PointerUp{{1}, at(7)});
    require(notes().anchor == 2 && notes().caret == 7, "Shift+press must extend from the anchor");
    // A double click selects the word, and its drag whole words back over the row above.
    time += TextPointerDispatcher::default_double_click_time;
    replace("alpha beta\ngamma");
    const auto words = app.caret_layout(TextField::notes, notes().text)->first;
    const auto inside = [&](std::size_t offset) {
        const auto caret = words.caret(offset);
        return Point{presented_at.x + caret.origin.x + 1, presented_at.y + caret.origin.y + caret.size.height / 2};
    };
    executions = app.executions;
    press(PointerDown{{1}, inside(12)});
    press(PointerUp{{1}, inside(12)});
    press(PointerDown{{1}, inside(12)});
    require(notes().anchor == 11 && notes().caret == 16 && app.executions == executions + 2,
            "A double click must select the word with one command");
    press(PointerMove{{1}, inside(7)});
    press(PointerUp{{1}, inside(7)});
    require(notes().anchor == 16 && notes().caret == 6 && app.executions == executions + 3,
            "Dragging on must select whole words and keep the first one");
    replace("abcdef\nx\nabcdef");
    input(KeyDown{Key::home, {.control = true}});
    press(PointerDown{{1}, at(2)});
    press(PointerUp{{1}, at(2)});
    press(PointerDown{{1}, at(7), PointerButton::primary, {.shift = true}});
    press(PointerUp{{1}, at(7)});
    const auto painted = [&](Rect rect) {
        rect.origin = {presented_at.x + rect.origin.x, presented_at.y + rect.origin.y};
        return std::any_of(app.view.paint.commands.begin(), app.view.paint.commands.end(),
                           [&](const DrawCommand& command) {
                               const auto* fill = std::get_if<DrawRect>(&command);
                               return fill && fill->rect == rect;
                           });
    };
    const auto selected = presented.range(2, 7);
    require(selected.size() == 1 && painted(selected[0]) && painted(presented.caret(7)),
            "The focused notes must paint the selection and the caret");
    // The caret blinks in presented frames from the first one that shows it, and a move shows it again. The selection
    // and the accepted paint stay as they are.
    double now = 100;
    const auto shows = [&](const UiDrawList& paint, Rect rect) {
        rect.origin = {presented_at.x + rect.origin.x, presented_at.y + rect.origin.y};
        return std::any_of(paint.commands.begin(), paint.commands.end(), [&](const DrawCommand& command) {
            const auto* fill = std::get_if<DrawRect>(&command);
            return fill && fill->rect == rect;
        });
    };
    app.present(now - 50); // Settles what the edits above eased.
    app.present(now - 40);
    input(KeyDown{Key::right, {.shift = true}});
    input(KeyDown{Key::left, {.shift = true}});
    const double blink = CaretBlinkOptions{}.interval;
    require(shows(app.present(now), presented.caret(7)) && app.caret_changes_at(now) == now + blink &&
                !app.animating(now),
            "The first frame must show the caret and need the next one only when it hides");
    const auto hidden = app.present(now + blink);
    require(!shows(hidden, presented.caret(7)) && shows(hidden, selected[0]) && painted(presented.caret(7)) &&
                hidden.commands.size() + 1 == app.view.paint.commands.size(),
            "A hidden caret must leave everything else in the frame");
    require(&app.present(now + 2 * blink) == &app.view.paint, "The caret must appear again");
    now += 3 * blink;
    app.present(now);
    input(KeyDown{Key::left, {.shift = true}});
    require(shows(app.present(now), presented.caret(6)) && app.caret_changes_at(now) == now + blink,
            "A moved caret must show at once");
    now += 20;
    require(&app.present(now) == &app.view.paint && !app.caret_changes_at(now),
            "Blinking must stop, with the caret shown, when nothing is typed");
    input(KeyDown{Key::right, {.shift = true}});
    app.present(now);
    app.focus_id("position-z");
    app.present(now + 1);
    require(!app.caret_changes_at(now + 1), "Without a focused text field no caret blinks");
    require(!painted(selected[0]) && !painted(presented.caret(7)) &&
                !app.text_cursor(app.view.reachable("position-z-field")) &&
                !app.text_cursor(app.view.reachable("notes-label")),
            "Notes without focus must paint no editing state");
    app.focus_id("notes");

    // Long notes scroll inside their field: typing keeps the caret in sight, a wheel looks elsewhere, and a selection
    // dragged below the field goes on while the pointer is held there.
    std::string many = "1";
    for (int row = 2; row <= 30; ++row) many += "\n" + std::to_string(row);
    replace(many);
    const auto field = [&] { return app.view.box("notes-field"); };
    const auto in_sight = [&] {
        const auto caret = *app.caret_rect();
        const auto sight = field().padding_box();
        return caret.origin.y >= sight.origin.y &&
               caret.origin.y + caret.size.height <= sight.origin.y + sight.size.height;
    };
    const float bottom = field().scroll_limit().y;
    require(field().border_box.size.height == 160 && bottom > 0 && field().scroll->offset.y == bottom && in_sight(),
            "Long notes must keep the field's height and show the caret at their end");
    input(KeyDown{Key::home, {.control = true}});
    require(field().scroll->offset.y == 0 && in_sight(), "The caret must bring the first row into sight");
    const auto middle = field().padding_box();
    const Point over{middle.origin.x + 20, middle.origin.y + middle.size.height / 2};
    press(Scroll{over, {0, 60}});
    require(field().scroll->offset.y == 60 && !in_sight(), "A wheel must scroll the notes away from the caret");
    input(KeyDown{Key::right});
    require(in_sight(), "A moved caret must come back into sight");
    press(PointerDown{{1}, over});
    const auto pressed_at = notes().anchor;
    press(PointerMove{{1}, {over.x, middle.origin.y + middle.size.height + 40}});
    const auto reached = notes().caret;
    now += 1;
    app.advance(now);
    for (int frame = 0; frame < 200 && app.scrolls_selection(); ++frame) app.advance(now += .016);
    require(reached > pressed_at && reached < many.size() && notes().anchor == pressed_at &&
                notes().caret == many.size() && field().scroll->offset.y == bottom && app.feedback.empty(),
            "A selection held below the field must go on to the last row");
    press(PointerUp{{1}, {over.x, middle.origin.y + middle.size.height + 40}});
    require(!app.scrolls_selection(), "A release must end the scrolling");

    // Long text wraps in the narrow pane, where the notes sit below their caption; Up/Down and End follow the
    // wrapped rows.
    app.resize({492, 360 + status_bar_height});
    constexpr std::size_t long_line = 90;
    replace(std::string(long_line, 'w'));
    const auto [wrapped, wrapped_origin] = *app.caret_layout(TextField::notes, notes().text);
    const auto last = wrapped.line_of(long_line);
    require(wrapped.lines.size() >= 3 && !wrapped.lines[0].hard && last == wrapped.lines.size() - 1 &&
                app.view.box("notes-value").content_box().size.height ==
                    static_cast<float>(wrapped.lines.size()) * wrapped.line_height,
            "A long notes line must wrap in the narrow pane");
    const auto x = wrapped.caret(long_line).origin.x;
    input(KeyDown{Key::up});
    require(notes().caret == wrapped.offset_at(last - 1, x) && wrapped.line_of(notes().caret) == last - 1,
            "Up must move by wrapped row within one line");
    input(KeyDown{Key::end});
    require(notes().caret == wrapped.line_end(last - 1) && wrapped.line_of(notes().caret) == last - 1,
            "End must stay on its wrapped row");
    input(KeyDown{Key::home});
    require(notes().caret == wrapped.lines[last - 1].begin, "Home must move to the wrapped row's start");
    app.resize(default_viewport);

    // Paste normalizes platform line breaks; copy keeps LF for the host adapter.
    std::string clipboard;
    app.clipboard_read = [&]() -> Result<std::string> { return {clipboard, {}}; };
    app.clipboard_write = [&](std::string_view text) {
        clipboard = text;
        return std::vector<Diagnostic>{};
    };
    replace("abcdef\nx\nabcdef");
    require(app.try_text(TextField::notes, {notes().owner, notes().revision, TextEditSelection{3, 9}}).status ==
                CommandOutcomeStatus::success,
            "Notes selection failed");
    input(KeyDown{Key::c, {.control = true}});
    require(clipboard == "def\nx\n" && notes().text == "abcdef\nx\nabcdef", "Copy must keep the selected LF bytes");
    clipboard = "one\r\ntwo\rthree";
    input(KeyDown{Key::v, {.control = true}});
    require(notes().text == "abcone\ntwo\nthreeabcdef" && notes().caret == 16 && app.feedback.empty(),
            "Paste must replace the selection with CRLF and CR normalized to LF");
    input(KeyDown{Key::x, {.control = true}});
    require(notes().text == "abcone\ntwo\nthreeabcdef", "Cut with an empty selection must do nothing");

    // The caret and Backspace take an accented letter and an emoji sequence as one character each.
    replace("e\xcc\x81\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7"); // e, U+0301; woman, ZWJ, girl
    input(KeyDown{Key::left});
    require(notes().caret == 3, "Left must cross a whole emoji sequence");
    input(KeyDown{Key::left});
    require(notes().caret == 0, "Left must cross a letter with its mark");
    input(KeyDown{Key::end});
    input(KeyDown{Key::backspace});
    require(notes().text == "e\xcc\x81" && notes().caret == 3, "Backspace must remove a whole emoji sequence");
    input(KeyDown{Key::backspace});
    require(notes().text.empty(), "Backspace must remove a letter with its mark");

    // Word keys stop where the script changes: settings (kanji), wo, change (kanji), suru.
    const std::string settings = "\xe8\xa8\xad\xe5\xae\x9a", wo = "\xe3\x82\x92", change = "\xe5\xa4\x89\xe6\x9b\xb4";
    const std::string suru = "\xe3\x81\x99\xe3\x82\x8b";
    replace(settings + wo + change + suru);
    input(KeyDown{Key::left, {.control = true}});
    require(notes().caret == 15, "Ctrl+Left must stop before the last run of hiragana");
    input(KeyDown{Key::backspace, {.control = true}});
    require(notes().text == settings + wo + suru && notes().caret == 9, "Ctrl+Backspace must remove one run of kanji");

    // Japanese composition presents in the notes and places candidates on the caret's row.
    replace("ab\ncd");
    executions = app.executions;
    app.ime({Kind::start});
    app.ime({Kind::update, "\xe3\x81\xab\xe3\x81\xbb", 6}); // niho preedit
    require(app.composing() && notes().composition && notes().text == "ab\ncd" &&
                app.observed_value("notes") == "ab\ncd\xe3\x81\xab\xe3\x81\xbb" && app.executions == executions + 2,
            "Preedit must appear in the notes through ordinary edit commands");
    const auto [shown, shown_origin] = *app.caret_layout(TextField::notes, "ab\ncd\xe3\x81\xab\xe3\x81\xbb");
    const float advance = app.view.styles[app.view.tree->find("notes-value")->index].text.size * .5f;
    const auto caret = app.caret_rect();
    require(caret && caret->origin.y == shown_origin.y + shown.line_height &&
                caret->origin.x == shown_origin.x + 6 * advance,
            "Candidate placement must follow the preedit caret on its row");
    app.ime({Kind::commit, "\xe6\x97\xa5\xe6\x9c\xac"}); // Japanese kanji
    require(!app.composing() && notes().text == "ab\ncd\xe6\x97\xa5\xe6\x9c\xac" && notes().caret == 11,
            "Commit must replace the captured notes range once");
    app.ime({Kind::start});
    app.ime({Kind::update, "\xe3\x81\x82", 3});
    input(KeyDown{Key::tab});
    require(!app.composing() && notes().text == "ab\ncd\xe6\x97\xa5\xe6\x9c\xac",
            "Focus movement must cancel notes preedit without committing it");

    // The name editor stays single-line: Enter changes nothing.
    app.focus_id("name");
    const auto name = app.state.item().name;
    executions = app.executions;
    input(KeyDown{Key::enter});
    require(app.state.item().name == name && app.executions == executions, "Enter must not edit the name");

    // Oversized notes reject with recoverable feedback.
    app.focus_id("notes");
    const auto before = notes();
    input(kumihimo::TextInput{std::string(max_text_edit_bytes, 'n')});
    require(notes() == before && app.feedback == "Notes edit could not finish. Text must fit within 4096 UTF-8 bytes.",
            "Oversized notes must reject and keep the accepted text");

    // Notes stay per item and survive Reset like the display name.
    const auto edited = notes();
    app.action("hierarchy-item-sphere");
    require(notes().text.empty() && app.observed_value("notes").empty() && notes().owner != edited.owner,
            "Each item must own its notes");
    app.action("hierarchy-item-cube");
    require(notes() == edited && app.observed_value("notes") == edited.text, "Selection must retain edited notes");
    app.action("tool-reset");
    require(notes() == edited && !app.view.tree->find("modified-badge"),
            "Reset must keep notes, and notes must not mark the item modified");
}
void history_smoke() {
    App app;
    // Leave room below the card for every General row.
    app.resize({960, 540 + status_bar_height});
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto type = [&](std::string_view text) {
        for (const char c : text) input(kumihimo::TextInput{std::string(1, c)});
    };
    const auto undo = [&] { input(KeyDown{Key::z, {.control = true}}); };
    const auto redo = [&] { input(KeyDown{Key::y, {.control = true}}); };
    const auto focused = [&](std::string_view id) { return app.view.focused == app.view.tree->find(id); };
    const auto& history = app.state.history;
    const auto enabled = [&](const char* id) { return app.observed(id).enabled; };
    const auto shown = [&](bool can_undo, bool can_redo) {
        return history.can_undo() == can_undo && history.can_redo() == can_redo && enabled("tool-undo") == can_undo &&
               enabled("tool-redo") == can_redo;
    };
    require(app.observed("tool-undo").role == SemanticRole::button && app.observed_name("tool-undo") == "Undo" &&
                app.observed_name("tool-redo") == "Redo" && shown(false, false),
            "Undo and Redo must be disabled toolbar buttons before any edit");
    auto executions = app.executions;
    undo();
    redo();
    require(app.executions == executions, "Shortcuts must run nothing without history");
    for (const float width : {960.f, heading_min_width, heading_min_width - 1, 492.f}) {
        app.resize({width, 540 + status_bar_height});
        const auto content = app.view.box("application").content_box();
        const auto last = app.view.box("tool-redo").border_box;
        const auto bar = app.view.box("history-separator").border_box;
        const auto heading = app.view.tree->find("heading");
        require(last.origin.x + last.size.width <= content.origin.x + content.size.width + 1e-3f &&
                    bar.size.width == 1 && bar.origin.x < app.view.box("tool-undo").border_box.origin.x &&
                    heading.has_value() == (width >= heading_min_width) &&
                    (!heading ||
                     app.view.box("heading").border_box.origin.x + app.view.box("heading").border_box.size.width <=
                         app.view.box("item-tools").border_box.origin.x + 1e-3f),
                "Undo and Redo must follow their Separator inside the header at every supported width");
    }
    app.resize({960, 540 + status_bar_height});

    // Consecutive typing in one field is one entry; Undo restores the text and its selection.
    app.focus_id("name");
    input(KeyDown{Key::end});
    const auto original = app.state.item().name;
    type("abc");
    require(app.state.item().name.text == "Cubeabc" && history.entries.size() == 1 && shown(true, false),
            "Typing must merge into one history entry");
    const auto typed = app.state.item().name;
    executions = app.executions;
    undo();
    const auto& undone = app.state.item().name;
    require(undone.text == "Cube" && undone.caret == original.caret && undone.anchor == original.anchor &&
                undone.revision > typed.revision && app.observed_name("hierarchy-item-cube") == "Cube" &&
                app.executions == executions + 1 && shown(false, true) && focused("name"),
            "Ctrl+Z must restore the typed name, its caret and the Hierarchy label through one command");
    require(app.try_edit({typed.owner, typed.revision, TextEditInsert{"!"}}).status != CommandOutcomeStatus::success &&
                app.state.item().name.text == "Cube",
            "Requests against the replaced revision must reject");
    redo();
    require(app.state.item().name.text == "Cubeabc" && app.state.item().name.caret == typed.caret && shown(true, false),
            "Ctrl+Y must reapply the typed name");
    undo();
    require(app.state.item().name.text == "Cube", "Ctrl+Z must undo again after Ctrl+Y");
    input(KeyDown{Key::z, {.shift = true, .control = true}});
    require(app.state.item().name.text == "Cubeabc" && history.entries.size() == 1, "Ctrl+Shift+Z must redo");

    // Redo and moving focus away end the typing entry.
    type("d");
    require(history.entries.size() == 2, "Typing after Redo must start a new entry");
    input(KeyDown{Key::tab});
    input(KeyDown{Key::tab, {.shift = true}});
    require(focused("name"), "Shift+Tab must return to the name editor");
    type("e");
    require(app.state.item().name.text == "Cubeabcde" && history.entries.size() == 3,
            "Typing after a focus change must start a new entry");
    undo();
    require(app.state.item().name.text == "Cubeabcd", "Undo must remove only the typing after the focus change");
    undo();
    undo();
    require(app.state.item().name.text == "Cube" && shown(false, true), "Undo must reach the first state");
    redo();
    // A new edit after Undo discards the redo branch.
    app.action("enabled");
    require(!app.state.item().enabled && app.state.item().name.text == "Cubeabc" && history.entries.size() == 2 &&
                shown(true, false),
            "A new edit must discard the redo branch");

    // Paste is its own entry between typed text.
    std::string clipboard = "yz";
    app.clipboard_read = [&]() -> Result<std::string> { return {clipboard, {}}; };
    app.focus_id("name");
    input(KeyDown{Key::end});
    type("x");
    input(KeyDown{Key::v, {.control = true}});
    type("w");
    require(app.state.item().name.text == "Cubeabcxyzw" && history.entries.size() == 5,
            "Paste must form its own entry between typed text");
    undo();
    undo();
    require(app.state.item().name.text == "Cubeabcx", "Undo must remove typing, then the paste");
    redo();
    redo();
    require(app.state.item().name.text == "Cubeabcxyzw", "Redo must restore the paste and the typing");

    // View state is not history: selection, sections, help topics, disclosure and menus record nothing.
    const auto entries = history.entries.size();
    for (const auto* id : {"hierarchy-item-sphere", "hierarchy-item-cube", "help-header-editing",
                           "sections-tab-display", "sections-tab-general", "actions"})
        app.action(id);
    input(KeyDown{Key::escape});
    require(history.entries.size() == entries && app.state.menu == OpenMenu::none,
            "Navigation and presentation must not record history");

    // Undo returns to the item and Inspector section where the edit was made.
    app.action("sections-tab-display");
    app.action("visibility-option-hidden");
    app.action("sections-tab-general");
    app.action("hierarchy-item-sphere");
    undo();
    require(app.state.selected == "cube" && app.state.section == "display" &&
                app.state.item().visibility == "inherited" &&
                app.observed_checked("visibility-option-inherited") == true,
            "Undo must restore the Display value and show the item and section it belongs to");
    app.action("sections-tab-general");
    redo();
    require(app.state.section == "display" && app.state.item().visibility == "hidden", "Redo must reapply Visibility");
    app.action("sections-tab-general");

    // Reset is one entry; a pending numeric draft survives unrelated history traversal.
    app.action("amount");
    app.action("tool-reset");
    require(app.state.item().enabled && app.state.item().amount == 50 && app.state.item().visibility == "inherited",
            "Reset must restore the properties");
    app.focus_id("scale");
    input(KeyDown{Key::a, {.control = true}});
    type("2.5");
    const auto drafts = history.entries.size();
    undo();
    const auto& reset = app.state.item();
    require(history.entries.size() == drafts && !reset.enabled && reset.amount == 55 && reset.visibility == "hidden" &&
                reset.scale_draft.text == "2.5" && reset.scale == 1,
            "Undo of Reset must restore every property and keep the pending Scale draft");
    redo();
    app.focus_id("scale");
    input(KeyDown{Key::enter});
    require(app.state.item().scale == 2.5, "Enter must apply the Scale draft");
    undo();
    require(app.state.item().scale == 1 && app.state.item().scale_draft.text == "1",
            "Undo of an applied number must replace its draft with the restored value");
    redo();

    // A pointer scrub is one entry; Escape back to its start leaves none; shortcuts wait for release.
    const auto start = app.view.reachable("scale-label");
    input(PointerDown{{1}, start}, CommandSource::pointer);
    input(PointerMove{{1}, {start.x + 12, start.y}}, CommandSource::pointer);
    input(PointerMove{{1}, {start.x + 24, start.y}}, CommandSource::pointer);
    undo();
    require(app.state.item().scale == 3.1 && history.can_undo() && !history.can_redo(),
            "Ctrl+Z must wait while a scrub is pressed");
    input(PointerUp{{1}, {start.x + 24, start.y}}, CommandSource::pointer);
    const auto scrubbed = history.entries.size();
    undo();
    require(app.state.item().scale == 2.5, "Undo must remove a whole scrub");
    redo();
    input(PointerDown{{1}, start}, CommandSource::pointer);
    input(PointerMove{{1}, {start.x + 12, start.y}}, CommandSource::pointer);
    input(KeyDown{Key::escape});
    input(PointerUp{{1}, {start.x + 12, start.y}}, CommandSource::pointer);
    require(app.state.item().scale == 3.1 && history.entries.size() == scrubbed,
            "A scrub cancelled with Escape must leave no entry");

    // A Slider drag is one entry.
    const auto thumb = app.view.reachable("amount-thumb");
    const auto track = app.view.box("amount-track").border_box;
    input(PointerDown{{1}, thumb}, CommandSource::pointer);
    input(PointerMove{{1}, {track.origin.x + track.size.width * .75f, thumb.y}}, CommandSource::pointer);
    input(PointerMove{{1}, {track.origin.x + track.size.width + 40, thumb.y}}, CommandSource::pointer);
    input(PointerUp{{1}, {track.origin.x + track.size.width + 40, thumb.y}}, CommandSource::pointer);
    require(app.state.item().amount == 100 && history.entries.size() == scrubbed + 1,
            "A Slider drag must record one entry");
    undo();
    require(app.state.item().amount == 50, "Undo must restore the value before the Slider drag");
    redo();

    // Reordering is history; Undo restores the Hierarchy order.
    app.focus_id("hierarchy-item-sphere");
    input(KeyDown{Key::down, {.alt = true}});
    require(app.state.items[2].id == "light" && app.state.items[3].id == "sphere", "Alt+Down must move Sphere");
    undo();
    require(app.state.items[2].id == "sphere" && app.state.items[3].id == "light" && app.state.selected == "cube",
            "Undo must restore the Hierarchy order");
    redo();
    require(app.state.items[3].id == "sphere", "Redo must move Sphere again");

    // The toolbar buttons share the commands; an exhausted button passes focus to its partner.
    while (history.cursor > 1) undo();
    app.focus_id("tool-undo");
    executions = app.executions;
    input(Activate{});
    require(app.executions == executions + 1 && !history.can_undo() && focused("tool-redo") && shown(false, true) &&
                app.state.item().name.text == "Cube",
            "The last toolbar Undo must move focus to Redo");
    input(Activate{});
    require(focused("tool-redo") && history.cursor == 1, "Toolbar Redo must run through its own command");
    const auto point = app.view.reachable("tool-undo");
    input(PointerDown{{1}, point}, CommandSource::pointer);
    input(PointerUp{{1}, point}, CommandSource::pointer);
    require(!history.can_undo(), "A pointer press must undo");

    // A rejected presentation keeps the accepted state and history position.
    redo();
    app.text.reject = true;
    undo();
    app.text.reject = false;
    require(history.cursor == 1 && app.state.item().name.text == "Cubeabc" &&
                app.feedback == "Undo could not finish. Try again.",
            "A rejected Undo must keep the accepted items and history");
    undo();
    require(!history.can_undo() && app.feedback.empty(), "A later Undo must succeed and clear the notice");

    // History is bounded; the oldest entries are dropped. Recording needs no presentation.
    auto bounded = initial_state();
    for (std::size_t i = 0; i <= history_limit; ++i) {
        auto next = bounded;
        next.item().amount = static_cast<int>(i % 2) * 5;
        record(bounded, next, "item.amount", std::to_string(i));
        bounded = std::move(next);
    }
    require(bounded.history.entries.size() == history_limit && bounded.history.cursor == history_limit &&
                bounded.history.entries.front()->before[1].amount == 0 &&
                bounded.history.entries.front()->after[1].amount == 5,
            "History must keep its latest entries up to the limit");
    std::cout << "Inspector history: typing merge, focus split, paste, view state, item/section return, Reset, "
                 "drafts, scrub, Slider, reorder, toolbar, rejection and bound passed.\n";
}
void label_smoke() {
    App app;
    // Leave room below the card for every General row.
    app.resize({960, 640 + status_bar_height});
    std::chrono::microseconds time{};
    const auto focused = [&](std::string_view id) { return app.view.focused == app.view.tree->find(id); };
    const auto click = [&](std::string_view id) {
        const auto point = app.view.reachable(id);
        app.input({++time, PointerDown{{1}, point}}, CommandSource::pointer);
        app.input({++time, PointerUp{{1}, point}}, CommandSource::pointer);
    };
    const auto header = app.view.box("application").padding_box();
    const auto tools = app.view.box("item-tools").border_box;
    const auto space = app.view.box("header-space").border_box;
    // The application's 12-unit padding ends its content box.
    require(std::abs(tools.origin.x + tools.size.width - (header.origin.x + header.size.width - 12)) < 1e-3f &&
                space.size.width > 0 && std::abs(space.origin.x + space.size.width + 16 - tools.origin.x) < 1e-3f,
            "The header Spacer must keep the item tools at the trailing edge");
    const auto gap = Point{space.origin.x + space.size.width / 2, space.origin.y + space.size.height / 2};
    require(take(hit_test(app.view.hit(), gap)).target != app.view.tree->find("header-space"),
            "The header Spacer must not take pointer hits");

    const auto item = app.state.item();
    const auto executions = app.executions;
    for (const auto& [caption, target] :
         {std::pair{"name-caption", "name"}, std::pair{"enabled-caption", "enabled"},
          std::pair{"amount-caption", "amount"}, std::pair{"scale-caption", "scale"},
          std::pair{"position-caption", "position-x"}, std::pair{"notes-caption", "notes"}}) {
        app.focus_id("actions");
        click(caption);
        require(focused(target) && app.observed(caption).role == SemanticRole::text,
                "A press on a General caption must focus the control it labels");
    }
    require(app.executions == executions && app.state.item() == item,
            "Caption presses must not run commands or change the item");
    require(app.observed("name").name == "Name" && app.observed("scale").name == "Scale",
            "Captions must not rename the controls they label");

    app.action("sections-tab-display");
    for (const auto& [caption, target] :
         {std::pair{"visibility-caption", "visibility-option-inherited"}, std::pair{"shadows-caption", "shadows"},
          std::pair{"purpose-caption", "purpose"}, std::pair{"display-color-caption", "display-color"}}) {
        app.focus_id("actions");
        click(caption);
        require(focused(target) && app.state.menu == OpenMenu::none,
                "A press on a Display caption must focus its control without opening it");
    }
    require(app.state.item() == item, "Display caption presses must not change the item");
}
// The help below the card is an Accordion: Items starts open and Text editing closed. Each header is a
// Tab stop that toggles its own topic through one command and keeps focus; topics open independently.
void help_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto focused = [&](std::string_view id) { return app.view.focused == app.view.tree->find(id); };
    const auto shown = [&](std::string_view id) { return app.view.tree->find(id).has_value(); };
    {
        const auto& items = app.observed("help-header-items");
        require(items.role == SemanticRole::button && items.name == "Items" && items.expanded == true &&
                    items.focusable && app.observed_name("help-header-editing") == "Text editing" &&
                    app.observed("help-header-editing").expanded == false && shown("help-panel-items") &&
                    !shown("help-panel-editing"),
                "Help must start with Items open and Text editing closed");
        // Each help line is a RichText paragraph named by its whole text, with bold keys and a link.
        const auto& drag = app.observed("help-items-2");
        const auto& link = app.observed("help-items-3-link-items");
        require(drag.role == SemanticRole::paragraph && drag.name == "Drag rows or Alt+Up/Down to reorder." &&
                    app.observed_name("help-items-3") == "Edit every item in the Items table." &&
                    link.role == SemanticRole::link && link.name == "Items table" && link.focusable &&
                    link.actions.size() == 1 && link.actions[0].action == "section.items",
                "Help lines must be paragraphs whose link runs Show Items");
        const auto& tree = *app.view.tree;
        // A line may break after the slash, so the key name is two units; the second holds the space after it too.
        const auto units = tree.children(*tree.find("help-items-2-line-1"));
        const auto first = units.at(3), rest = tree.children(units.at(4)).at(0);
        const auto bold = [&](NodeHandle node, std::string_view text) {
            return std::get<std::string>(tree.get(node)->properties.at("text")) == text &&
                   app.view.styles[node.index].text.weight == 700;
        };
        require(bold(first, "Alt+Up/") && bold(rest, "Down"), "Help must show key names in bold");
    }
    // The link is a Tab stop between the help headers. A press on it shows the Items table through one command.
    {
        app.focus_id("help-header-items");
        input(KeyDown{Key::tab});
        require(focused("help-items-3-link-items"), "Tab must move from the Items header to its help link");
        input(KeyDown{Key::tab});
        require(focused("help-header-editing"), "Tab must move from the help link to the next header");
        const auto point = app.view.reachable("help-items-3-link-items");
        const auto executions = app.executions;
        input(PointerDown{{1}, point}, CommandSource::pointer);
        input(PointerUp{{1}, point}, CommandSource::pointer);
        require(app.state.section == "items" && app.executions == executions + 1,
                "Pressing the help link must show the Items table through one command");
        app.action("sections-tab-general");
    }
    app.focus_id("help-header-editing");
    auto executions = app.executions;
    input(Activate{});
    require(app.state.help_open.contains("editing") && app.executions == executions + 1 &&
                focused("help-header-editing") && app.observed("help-header-editing").expanded == true &&
                shown("help-panel-editing") && shown("help-panel-items"),
            "Activate must open Text editing through one command without closing Items");
    const auto point = app.view.reachable("help-header-items");
    executions = app.executions;
    input(PointerDown{{1}, point}, CommandSource::pointer);
    input(PointerUp{{1}, point}, CommandSource::pointer);
    require(!app.state.help_open.contains("items") && app.executions == executions + 1 &&
                focused("help-header-items") && app.observed("help-header-items").expanded == false &&
                !shown("help-panel-items") && shown("help-panel-editing"),
            "A header press must focus it and close only its topic");
    app.action("hierarchy-item-sphere");
    require(!app.state.help_open.contains("items") && app.state.help_open.contains("editing"),
            "Open help topics must survive item selection");
    app.action("help-header-editing");
    require(app.state.help_open.empty() && !shown("help-panel-editing"), "A header must close its open topic");
}
// Hover, selection and switch feedback ease through host-clock frames while layout, hit testing and semantics
// follow each accepted view immediately; an interrupted fade reverses from the presented color.
void transition_smoke() {
    App app;
    const auto style = [&](StyleView styles, std::string_view id) -> const ResolvedStyle& {
        return styles[app.view.tree->find(id)->index];
    };
    double now = 100;
    require(&app.present(now) == &app.view.paint && !app.animating(now),
            "A settled Inspector presents its accepted frame");
    const auto rest = style(app.view.styles, "hierarchy-item-sphere").background;
    const auto layout = *app.view.layout;
    const auto semantic = take(capture_semantics(app.view.semantic(), 1));
    const auto target = take(hit_test(app.view.hit(), app.view.center("hierarchy-item-sphere"))).target;
    // Pixels near the row's trailing edge, away from its label.
    CpuFrameCapture frames;
    const auto row = app.view.box("hierarchy-item-sphere").border_box;
    const auto pixel = [&](UiDrawList paint) {
        std::erase_if(paint.commands,
                      [](const auto& command) { return std::holds_alternative<DrawGlyphRun>(command); });
        const auto image = take(frames.capture({0, app.viewport, 1, take(capture_extent(app.viewport, 1)), &paint}));
        const auto at = (std::size_t(row.origin.y + row.size.height / 2) * image.extent.width +
                         std::size_t(row.origin.x + row.size.width - 6)) *
                        4;
        return std::array<int, 3>{image.pixels[at], image.pixels[at + 1], image.pixels[at + 2]};
    };
    const auto resting = pixel(app.view.paint);
    app.input({0us, PointerMove{{1}, app.view.center("hierarchy-item-sphere")}}, CommandSource::pointer);
    const auto hover = style(app.view.styles, "hierarchy-item-sphere").background;
    require(hover == Color{.9f, .94f, 1, 1} && rest != hover, "Hover selects the row's hover fill");
    app.present(now);
    require(app.animating(now) && app.animating(now + .15) && !app.animating(now + .161),
            "Row hover feedback eases over 0.16 seconds");
    require(style(app.transitions.present(now), "hierarchy-item-sphere").background == rest,
            "The first frame after hover still presents the resting fill");
    const auto halfway = style(app.transitions.present(now + .08), "hierarchy-item-sphere").background;
    require(halfway.a > .5f && halfway.a < 1 && halfway.b == 1,
            "Ease-out passes halfway early and fades in the hover hue, not black");
    require(*app.view.layout == layout && take(capture_semantics(app.view.semantic(), 1)) == semantic &&
                take(hit_test(app.view.hit(), app.view.center("hierarchy-item-sphere"))).target == target,
            "Easing paint leaves geometry, semantics and hit testing on the accepted view");
    const auto hovered = pixel(app.view.paint);
    const auto eased = pixel(app.present(now + .04));
    require(resting != hovered && std::min(resting[0], hovered[0]) < eased[0] &&
                eased[0] < std::max(resting[0], hovered[0]),
            "A frame presented mid-fade lies between the resting and hovered pixels");
    // Leaving mid-fade reverses from the presented color instead of jumping to the hover fill first.
    now += .04;
    const auto reversing = style(app.transitions.present(now), "hierarchy-item-sphere").background;
    app.input({0us, PointerMove{{1}, app.view.center("actions")}}, CommandSource::pointer);
    app.present(now);
    require(style(app.transitions.present(now), "hierarchy-item-sphere").background == reversing &&
                app.animating(now + .15) && !app.animating(now + .161),
            "Leaving hover retargets from the presented fill and restarts the duration");
    now += .16;
    require(&app.present(now) == &app.view.paint && !app.animating(now), "The reversed fade settles at rest");

    // Selecting another row fades its fill and raises its shadow from transparent.
    app.action("hierarchy-item-sphere");
    app.present(now);
    const auto selected = style(app.view.styles, "hierarchy-item-sphere");
    const auto raising = style(app.transitions.present(now + .05), "hierarchy-item-sphere");
    require(selected.box_shadow && raising.box_shadow && raising.box_shadow->offset == selected.box_shadow->offset &&
                raising.box_shadow->color.a > 0 && raising.box_shadow->color.a < selected.box_shadow->color.a &&
                raising.z_index == selected.z_index,
            "Selection fades its elevation in while stacking follows the accepted view at once");
    now += .2;
    app.present(now);
    const auto dot_before = app.view.box("enabled-indicator").visual_bounds();
    app.action("enabled");
    const auto dot_target = app.view.box("enabled-indicator").visual_bounds();
    app.present(now);
    require(app.view.box("enabled-indicator").visual_bounds() == dot_before, "The dot starts at its previous bounds");
    const auto& dot_frame = app.present(now + .09);
    const auto dot_mid = app.view.box("enabled-indicator").visual_bounds();
    require(dot_mid.size.width == (dot_before.size.width + dot_target.size.width) * .5f &&
                app.view.box("enabled-indicator").border_box.size == Size{8, 8} &&
                std::any_of(dot_frame.commands.begin(), dot_frame.commands.end(),
                            [](const auto& command) { return std::holds_alternative<PushTransform>(command); }),
            "The Enabled dot paints its intermediate transform with stable allocation");
    now += .2;
    app.present(now);
    // The switch track on the Display tab eases between its on and off fills with the slower toggle timing.
    app.action("sections-tab-display");
    now += .2;
    app.present(now);
    const auto on = style(app.view.styles, "shadows-track").background;
    const auto thumb_on = app.view.box("shadows-thumb").visual_bounds();
    app.action("shadows");
    const auto off = style(app.view.styles, "shadows-track").background;
    const auto thumb_off = app.view.box("shadows-thumb").visual_bounds();
    app.present(now);
    require(on != off && app.animating(now + .17) && !app.animating(now + .181) &&
                style(app.transitions.present(now + .09), "shadows-track").background != off &&
                style(app.transitions.present(now + .09), "shadows-track").background != on,
            "The switch track eases its fill over 0.18 seconds");
    app.present(now + .09);
    const auto thumb_mid = app.view.box("shadows-thumb").visual_bounds();
    const auto thumb = *app.view.tree->find("shadows-thumb");
    const auto& observed = app.view.presented_inspection().elements[thumb.index].geometry;
    require(thumb_mid.origin.x == (thumb_on.origin.x + thumb_off.origin.x) * .5f && observed &&
                observed->border_box == thumb_mid &&
                take(hit_test(app.view.hit(), app.view.center("shadows-thumb"))).target == thumb &&
                app.observed_checked("shadows") == false,
            "The thumb's presented layout, hit and inspection agree while the accepted Switch is off");
    now += .2;
    require(&app.present(now) == &app.view.paint && app.view.box("shadows-thumb").visual_bounds() == thumb_off,
            "The thumb settles exactly at its accepted position");
    // A dragged row fades out and back as one layer: the presented frame keeps the layer until opacity settles.
    app.transitions.settle();
    const auto layer_opacity = [](const UiDrawList& paint) -> std::optional<float> {
        for (const auto& command : paint.commands)
            if (const auto* layer = std::get_if<PushLayer>(&command)) return layer->opacity;
        return std::nullopt;
    };
    const auto start = app.view.center("hierarchy-item-light");
    const auto below = app.view.center("hierarchy-item-camera");
    app.input({0us, PointerDown{{1}, start}}, CommandSource::pointer);
    app.input({0us, PointerMove{{1}, below}}, CommandSource::pointer);
    require(drag_source(app) == "light", "The fade check drags a row");
    app.present(now);
    auto fading = layer_opacity(app.present(now + .08));
    require(fading && *fading > .45f && *fading < 1, "A row starting to drag fades as one layer");
    now += .5;
    app.present(now);
    app.input({0us, PointerCancel{{1}}}, CommandSource::pointer);
    require(!drag_source(app) && style(app.view.styles, "hierarchy-item-light").composition == Composition::direct,
            "Cancelling the drag restores direct composition in the accepted view");
    app.present(now);
    fading = layer_opacity(app.present(now + .08));
    require(fading && *fading > .45f && *fading < 1, "A cancelled drag fades the row back as one layer");
    now += .5;
    require(&app.present(now) == &app.view.paint && !layer_opacity(app.view.paint),
            "The settled row paints directly again");
    // Reduced motion switches the thumb at once and shortens the track's fade; the accepted view is the same.
    const auto toggled = [&](Motion motion) {
        app.prefer(motion);
        now += 1;
        app.present(now);
        app.action("shadows");
        app.present(now);
        return app.view.box("shadows-thumb").visual_bounds();
    };
    const auto moved = toggled(Motion::reduced);
    require(moved == thumb_on && !app.transitions.geometry_running(now) && app.animating(now + .09) &&
                !app.animating(now + .101),
            "Reduced motion places the thumb at once and fades its track within 0.1 seconds");
    require(toggled(Motion::none) == thumb_off && !app.animating(now) && &app.present(now) == &app.view.paint,
            "Without motion the first frame after a change is the accepted one");
}

// The Hierarchy and Inspector are docked panels. Dragging a panel's tab moves it beside another panel
// group or into its tabs through the typed dock.move command; the layout is view state, so edits,
// selection and history stay as they were.
void dock_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::pointer) { app.input({++time, event}, source); };
    const auto focused = [&](std::string_view id) { return app.view.focused == app.view.tree->find(id); };
    const auto shows = [&](std::string_view id) { return app.view.tree->find(id).has_value(); };
    require(app.state.dock == default_dock() && shows("dock-split-main-handle") &&
                shows("dock-stack-left-tab-hierarchy") && shows("dock-stack-right-tab-inspector") &&
                app.observed("dock-stack-left-tab-hierarchy").name == "Hierarchy" &&
                app.observed("dock-split-main-handle").name.starts_with("Resize Panels"),
            "The default workspace must dock the Hierarchy left of the Inspector");
    const auto info = take(app.view.commands.lookup("dock.move"));
    require(info.descriptor.parameters.size() == 3 &&
                info.descriptor.parameters[0].choices.size() == panel_titles.size() &&
                info.descriptor.parameters[1].type == CommandParameterType::string &&
                info.descriptor.parameters[2].choices.size() == 5 && info.state.enabled,
            "dock.move must declare its panel, target and placement");
    require(!take(app.view.commands.lookup("dock.reset")).state.enabled,
            "Reset panel layout must be disabled in the default layout");

    // Edit the item first; docking must keep it and record no history.
    app.action("enabled");
    const auto item = app.state.item();
    const auto history = app.state.history.entries.size();
    const auto executions = app.executions;

    // A press without travel stays a tab click.
    const auto tab = app.view.reachable("dock-stack-right-tab-inspector");
    input(PointerDown{{1}, tab});
    input(PointerUp{{1}, tab});
    require(app.state.dock == default_dock() && !dock_drop(app) && focused("dock-stack-right-tab-inspector"),
            "A tab click must keep the layout");

    // Dragging the Inspector tab previews, then drops below the Hierarchy.
    const auto left = app.view.box("dock-stack-left").border_box;
    const Point below{left.origin.x + left.size.width / 2, left.origin.y + left.size.height - 12};
    const Point middle{left.origin.x + left.size.width / 2, left.origin.y + left.size.height / 2};
    input(PointerDown{{1}, tab});
    input(PointerMove{{1}, middle});
    require(app.docking() && dock_drop(app) && dock_drop(app)->placement == DockPlacement::center &&
                shows("dock-indicator") && app.executions == executions + 1,
            "The middle of the Hierarchy must preview joining its tabs without a command");
    require(app.view.box("dock-drag-preview").border_box.origin == Point{middle.x + 14, middle.y + 14} &&
                app.text_of("dock-drag-preview-label") == "Inspector" && app.unobserved("dock-drag-preview") &&
                take(hit_test(app.view.hit(), {middle.x + 18, middle.y + 18})).target !=
                    app.view.tree->find("dock-drag-preview-label"),
            "The dragged tab's title must follow the pointer without pointer input or a semantic entry");
    input(PointerMove{{1}, below});
    const auto preview = app.view.box("dock-indicator").border_box;
    require(dock_drop(app)->placement == DockPlacement::bottom && dock_drop(app)->stack == "left" &&
                std::abs(preview.origin.y + preview.size.height - (left.origin.y + left.size.height)) < 1e-3f &&
                std::abs(preview.size.height - (left.size.height - 8) / 2) < 1e-3f,
            "Near the bottom the preview must cover the lower half");
    require(take(hit_test(app.view.hit(), below)).target != app.view.tree->find("dock-indicator"),
            "The preview must not take pointer input");
    {
        // Over the status bar the chip would leave the window below the pointer, so it flips above it.
        const auto bounds = app.view.box("application").content_box();
        const Point edge{below.x, bounds.origin.y + bounds.size.height - 6};
        input(PointerMove{{1}, edge});
        const auto chip = app.view.box("dock-drag-preview").border_box;
        require(edge.y + 14 + chip.size.height > bounds.origin.y + bounds.size.height &&
                    chip.origin == Point{edge.x + 14, edge.y - 14 - chip.size.height},
                "Near the window's bottom edge the tab preview must flip above the pointer");
        input(PointerMove{{1}, below});
        require(dock_drop(app) && dock_drop(app)->placement == DockPlacement::bottom,
                "Returning near the bottom must preview the lower half again");
    }
    input(PointerUp{{1}, below});
    require(!app.docking() && !dock_drop(app) && !shows("dock-indicator") && !shows("dock-drag-preview") &&
                app.executions == executions + 2 && !shows("dock-stack-right") && shows("dock-split-split-1-handle") &&
                app.state.dock.root.axis == DockAxis::vertical &&
                dock_panels(app.state.dock) == std::vector<std::string>{"hierarchy", "inspector"},
            "A drop must move the Inspector below the Hierarchy with one command");
    require(app.state.item() == item && app.state.history.entries.size() == history && app.state.selected == "cube",
            "Docking must keep edits and record no history");
    const auto top = app.view.box("dock-stack-left").border_box;
    const auto bottom = app.view.box("dock-stack-stack-1").border_box;
    require(top.size.width == bottom.size.width && bottom.origin.y > top.origin.y + top.size.height &&
                app.state.dock.root.size == top.size.height,
            "The stacked panels must share the width and keep the resolved split size");
    require(take(app.view.commands.lookup("dock.reset")).state.enabled, "Reset panel layout must enable once moved");

    // The vertical handle resizes with arrows and pointer drags.
    app.focus_id("dock-split-split-1-handle");
    const auto stacked = app.state.dock.root.size;
    input(KeyDown{Key::down}, CommandSource::keyboard);
    require(app.state.dock.root.size == stacked + 8, "Down must grow the upper panel");
    const auto handle = app.view.center("dock-split-split-1-handle");
    require(app.vertical_cursor(handle) && !app.horizontal_cursor(handle),
            "A top/bottom handle needs a vertical cursor");
    input(PointerDown{{1}, handle});
    input(PointerMove{{1}, {handle.x, handle.y - 20}});
    require(app.resizing(), "A vertical handle drag must resize");
    input(PointerUp{{1}, {handle.x, handle.y - 20}});
    require(app.state.dock.root.size == stacked - 12 && app.state.item() == item, "A drag must resize by its distance");

    // Escape and a release outside every panel group cancel without a command.
    const auto moving = app.executions;
    const auto inspector_tab = app.view.reachable("dock-stack-stack-1-tab-inspector");
    input(PointerDown{{1}, inspector_tab});
    input(PointerMove{{1}, app.view.center("dock-stack-left")});
    require(dock_drop(app).has_value(), "Dragging over the Hierarchy must preview");
    input(KeyDown{Key::escape}, CommandSource::keyboard);
    require(!app.docking() && !dock_drop(app) && !shows("dock-drag-preview") && app.executions == moving,
            "Escape must cancel without a command and remove the preview");
    input(PointerUp{{1}, app.view.center("dock-stack-left")});
    require(app.executions == moving && app.state.dock.root.panes[1].panels == std::vector<std::string>{"inspector"},
            "The release after Escape must neither move nor show a panel");
    input(PointerDown{{1}, inspector_tab});
    input(PointerMove{{1}, app.view.center("heading")});
    require(!dock_drop(app), "The header must not preview a drop");
    input(PointerUp{{1}, app.view.center("heading")});
    require(app.executions == moving, "A release outside the panels must cancel");

    // Agents request the same typed command; moves the layout rejects change nothing.
    auto rejected = app.dock("inspector", "stack-1", DockPlacement::center, CommandSource::agent);
    require(rejected.status != CommandOutcomeStatus::success && rejected.diagnostics.front().code == "dock_move",
            "Joining the panel's own group must reject");
    rejected = app.dock("inspector", "missing", DockPlacement::left, CommandSource::agent);
    require(rejected.status != CommandOutcomeStatus::success && rejected.diagnostics.front().code == "dock_move",
            "An unknown target must reject");
    require(app.state.dock.root.panes[1].key == "stack-1", "Rejected moves must keep the layout");

    // Joining tabs: both panels share one group; the tabs show either one.
    require(app.dock("hierarchy", "stack-1", DockPlacement::center, CommandSource::agent).status ==
                    CommandOutcomeStatus::success &&
                !app.state.dock.root.split() &&
                app.state.dock.root.panels == std::vector<std::string>{"inspector", "hierarchy"} &&
                app.state.dock.root.active == "hierarchy" && shows("hierarchy") && !shows("inspector"),
            "The Hierarchy must join the Inspector's tabs and show");
    app.focus_id("dock-stack-stack-1-tab-inspector");
    app.action("dock-stack-stack-1-tab-inspector");
    require(app.state.dock.root.active == "inspector" && shows("inspector") && !shows("hierarchy") &&
                app.state.item() == item,
            "A tab must show its panel");
    input(KeyDown{Key::left}, CommandSource::keyboard);
    require(app.state.dock.root.active == "hierarchy" && focused("dock-stack-stack-1-tab-hierarchy"),
            "Arrows must move between panel tabs and show them");

    // A panel splits out of its own group beside the other panel.
    const auto group = app.view.box("dock-stack-stack-1").border_box;
    const auto from = app.view.reachable("dock-stack-stack-1-tab-hierarchy");
    const Point leftmost{group.origin.x + 12, group.origin.y + group.size.height / 2};
    input(PointerDown{{1}, from});
    input(PointerMove{{1}, leftmost});
    require(dock_drop(app) && dock_drop(app)->placement == DockPlacement::left,
            "The left edge of the panel's own group must preview a split");
    input(PointerUp{{1}, leftmost});
    require(app.state.dock.root.split() && app.state.dock.root.axis == DockAxis::horizontal &&
                app.state.dock.root.panes[0].panels == std::vector<std::string>{"hierarchy"} &&
                app.state.dock.root.panes[1].panels == std::vector<std::string>{"inspector"},
            "The Hierarchy must split out to the left");

    // Reset puts the panels back; Undo never changes the layout.
    require(app.invoke("dock.reset").status == CommandOutcomeStatus::success && app.state.dock == default_dock() &&
                !take(app.view.commands.lookup("dock.reset")).state.enabled,
            "Reset panel layout must restore the default workspace");
    app.dock("inspector", "left", DockPlacement::top, CommandSource::agent);
    const auto moved = app.state.dock;
    input(KeyDown{Key::z, {.control = true}}, CommandSource::keyboard);
    require(app.state.dock == moved && app.state.item().enabled != item.enabled,
            "Undo must revert the edit, not the layout");
    std::cout << "Inspector docking: tab click, drag preview and drop, stacked resize, cancellation, typed moves, "
                 "tabs, split-out and reset passed.\n";
}
// Panels close from their tabs, open where they were and come back after a restart through the layout file, whose
// damaged or newer contents leave the default layout.
void panels_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    const auto shows = [&](std::string_view id) { return app.view.tree->find(id).has_value(); };
    const auto focused = [&](std::string_view id) { return app.view.focused == app.view.tree->find(id); };
    const auto enabled = [&](std::string_view id) { return take(app.view.commands.lookup(id)).state.enabled; };
    const auto width = [&](std::string_view id) { return app.view.box(std::string(id)).border_box.size.width; };
    const auto success = CommandOutcomeStatus::success;
    const auto history = app.state.history.entries.size();

    // The close button, named for the panel it closes, leaves the whole workspace to the other group.
    const auto right = app.view.box("dock-stack-right").border_box;
    require(app.observed("dock-stack-right-close").name == "Close Inspector" &&
                app.observed("dock-stack-left-close").name == "Close Hierarchy" &&
                app.view.box("dock-stack-right-close").border_box.origin.x > app.view.center("dock-stack-right").x,
            "Each group must have a button that closes its shown panel");
    const auto close = app.view.reachable("dock-stack-right-close");
    input(PointerDown{{1}, close}, CommandSource::pointer);
    input(PointerUp{{1}, close}, CommandSource::pointer);
    require(!dock_panel_open(app.state.dock, "inspector") && !shows("dock-stack-right") && !shows("inspector") &&
                !shows("dock-split-main") && width("dock-stack-left") == width(dock_id) &&
                focused("dock-stack-left-tab-hierarchy") && !enabled("dock.close.inspector") && enabled("dock.reset"),
            "A closed panel must leave its space to the other group and focus to its tab");
    // Showing it puts it back with its size.
    require(app.invoke("dock.show.inspector").status == success && app.state.dock == default_dock() &&
                app.view.box("dock-stack-right").border_box == right && enabled("dock.close.inspector"),
            "A closed panel must open where it was");

    // Delete on a tab closes its panel; the group then shows its neighbor.
    require(app.invoke("dock.show.performance").status == success, "The Performance panel must open");
    app.focus_id("dock-stack-right-tab-performance");
    input(KeyDown{Key::delete_key});
    require(!shows("performance") && shows("inspector") && focused("dock-stack-right-tab-inspector") &&
                !app.observing() && dock_panel_stack(app.state.dock, "performance") == "right",
            "Delete must close the focused tab's panel and show the one beside it");
    input(KeyDown{Key::delete_key, {.shift = true}});
    require(shows("inspector"), "Delete with a modifier must close nothing");
    input(KeyDown{Key::delete_key});
    input(KeyDown{Key::delete_key, {}, true});
    require(!shows("inspector") && shows("hierarchy"), "A held Delete must close one panel");
    input(KeyDown{Key::delete_key});
    require(!app.state.dock.root.displayed() && !shows("hierarchy") && focused("menubar-view"),
            "Every panel can close, which leaves focus on the menu that opens them");
    // Group by group, in any order, each returns to its place.
    for (const auto* panel : {"performance", "hierarchy", "inspector"})
        require(app.invoke("dock.show." + std::string(panel)).status == success, "A closed panel must open again");
    require(app.state.dock.root.key == "main" && app.state.dock.root.size == default_dock().root.size &&
                app.state.dock.root.panes[1].panels == std::vector<std::string>{"inspector", "performance"} &&
                app.state.dock.root.panes[1].active == "inspector",
            "Panels closed together must return to their groups and order");
    require(app.state.history.entries.size() == history, "Closing and opening panels must record no history");

    // A restart: the next application opens with the arrangement the last one stored.
    struct Folder {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
                                     ("kumihimo-inspector-layout-" +
                                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        ~Folder() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } folder;
    const auto path = folder.path / "nested" / "layout.json";
    LayoutFile file(path);
    require(!take(file.load()), "A first run must find no layout");
    require(app.dock("inspector", "left", DockPlacement::bottom).status == success &&
                app.invoke("dock.close.performance").status == success,
            "The panels must move");
    const auto left = app.state.dock;
    require(file.save(left).empty(), "The layout must be stored");
    {
        App next;
        next.restore_layout(file);
        require(next.state.dock == left && next.feedback.empty() &&
                    next.view.box("dock-stack-stack-1").border_box == app.view.box("dock-stack-stack-1").border_box &&
                    !next.view.tree->find("performance"),
                "A restart must show the arrangement it was left in");
        require(next.invoke("dock.show.performance").status == success &&
                    dock_panel_stack(next.state.dock, "performance") == dock_panel_stack(left, "performance"),
                "A panel closed before the restart must open where it was");
    }
    // An unknown panel is left out; damage and a newer version are rejected, and the default stays.
    const auto restored = [&](const std::string& json) {
        std::ofstream(path, std::ios::binary | std::ios::trunc) << json;
        auto next = std::make_unique<App>();
        next->restore_layout(file);
        return next;
    };
    auto json = take(write_dock_layout(left));
    const auto replaced = [&](std::string_view from, std::string_view to) {
        auto text = json;
        const auto at = text.find(from);
        require(at != std::string::npos, "The stored layout has unexpected text");
        return text.replace(at, from.size(), to);
    };
    const auto pruned = restored(replaced("\"hierarchy\"]", "\"hierarchy\",\"console\"]"));
    require(pruned->state.dock == left && pruned->feedback.empty(), "An unknown stored panel must be left out");
    for (const auto& damaged :
         {std::string(), json.substr(0, json.size() / 2), replaced("\"version\":1", "\"version\":2")}) {
        const auto next = restored(damaged);
        require(next->state.dock == default_dock() && next->feedback_shown() &&
                    next->feedback.ends_with("The panels are in their default layout."),
                "An unusable stored layout must leave the default and say so");
    }
    std::cout << "Inspector panels: close button, Delete, reopening in place, every panel closed, restart and "
                 "unusable stored layouts passed.\n";
}
void workflow_smoke() {
    App app;
    std::chrono::microseconds time{};
    auto input = [&](auto event, CommandSource source = CommandSource::keyboard) {
        app.input({++time, event}, source);
    };
    auto click = [&](std::string_view id) {
        const auto point = app.view.reachable(id);
        input(PointerDown{{1}, point}, CommandSource::pointer);
        input(PointerUp{{1}, point}, CommandSource::pointer);
    };
    ReplayRecording recording;
    recording.context = app.context;
    recording.viewport = app.viewport;
    recording.document = app.view.tree->document();
    recording.styles.assign(app.view.styles.begin(), app.view.styles.end());
    auto replay = take(ReplaySession::open(recording, app.text));
    auto record = [&] { (void)take(replay.apply(app.recorded_view())); };
    const auto cube_point = app.view.center("hierarchy-item-cube");
    input(PointerMove{{1}, cube_point}, CommandSource::pointer);
    record();
    input(PointerDown{{1}, cube_point}, CommandSource::pointer);
    record();
    input(PointerUp{{1}, cube_point}, CommandSource::pointer);
    record();
    app.focus_id("name");
    input(KeyDown{Key::a, {.control = true}});
    input(kumihimo::TextInput{"Edited cube"});
    const auto edited_name = app.state.item().name;
    require(app.observed_name("hierarchy-item-cube") == "Edited cube" && app.observed_value("name") == "Edited cube",
            "Accepted name must agree between Hierarchy and Inspector");
    click("enabled");
    app.focus_id("amount");
    input(KeyDown{Key::right});
    const auto track = app.view.box("amount-track").border_box;
    const Point amount_point{track.origin.x + 4 + .75f * (track.size.width - 8),
                             track.origin.y + track.size.height / 2};
    input(PointerDown{{1}, amount_point}, CommandSource::pointer);
    input(PointerUp{{1}, amount_point}, CommandSource::pointer);
    require(app.state.item().amount == 75, "Pointer Slider input must accept the requested stop");
    for (int i = 0; i < 4; ++i) input(KeyDown{Key::left});
    const auto cube = app.state.item();
    require(!cube.enabled && cube.amount == 55, "Checkbox and numeric edits must be accepted");
    record();
    (void)take(replay.apply(ReplaySemanticAction{AuthorIdTarget{"hierarchy-item-sphere"}}));
    click("hierarchy-item-sphere");
    require(app.state.selected == "sphere" && app.state.item().name.text == "Sphere",
            "Selection must show independent values");
    app.focus_id("name");
    input(kumihimo::TextInput{"!"});
    input(KeyDown{Key::home, {.shift = true}});
    const auto sphere = app.state.item();
    record();
    app.focus_id("hierarchy-item-cube");
    input(Activate{}, CommandSource::gamepad);
    require(app.state.item() == cube && app.state.item().name == edited_name,
            "Returning to an item must retain name, selection, revision, enabled and amount");
    app.action("hierarchy-item-sphere");
    require(app.state.item() == sphere && sphere.name.anchor != sphere.name.caret,
            "Returning to another item must retain its independent noncollapsed byte selection");
    app.action("hierarchy-item-cube");
    const auto stale = app.try_edit({sphere.name.owner, sphere.name.revision, TextEditInsert{"wrong"}});
    require(stale.status == CommandOutcomeStatus::error && app.state.item() == cube,
            "An edit from another selected item must reject without changing values");
    app.text.reject = true;
    const auto accepted_generation = app.view.inspection.generation;
    const auto rejected = app.try_edit({cube.name.owner, cube.name.revision, TextEditInsert{"retry"}});
    require(rejected.status == CommandOutcomeStatus::error && app.state.item() == cube &&
                app.view.inspection.generation == accepted_generation,
            "Rejected presentation must retain the accepted item and inspection");
    app.text.reject = false;
    const auto retry = app.try_edit({cube.name.owner, cube.name.revision, TextEditInsert{"!"}});
    require(retry.status == CommandOutcomeStatus::success && app.state.item().name.text == "Edited cube!",
            "Rejected name edits must remain retryable");
    const auto saved = app.state.item();
    app.focus_id("hierarchy-item-scene");
    input(Navigate{Direction::left}, CommandSource::gamepad);
    require(!app.state.expanded && app.state.selected == "cube" && app.state.item() == saved,
            "Collapse must retain a selected descendant and its edits");
    input(Navigate{Direction::right}, CommandSource::gamepad);
    app.resize({520, 220 + status_bar_height});
    app.focus_id("amount");
    input(Scroll{app.view.center("inspector"), {0, -1000}}, CommandSource::pointer);
    require(app.view.box("inspector").scroll->offset.y == 0, "Inspector must scroll back to the top");
    // The section tabs start in flow below the item path; scrolled past them, they hold at the Inspector's top.
    const auto tabs_below =
        app.view.box("sections-list").border_box.origin.y - app.view.box("inspector").border_box.origin.y;
    input(Scroll{app.view.center("inspector"), {0, 80}}, CommandSource::pointer);
    require(app.view.box("inspector").scroll->offset.y > 0, "Inspector wheel input must change the accepted offset");
    input(Scroll{app.view.center("inspector"), {0, tabs_below}}, CommandSource::pointer);
    require(app.view.box("inspector").scroll->offset.y > tabs_below &&
                app.view.box("sections-list").border_box.origin.y == app.view.box("inspector").border_box.origin.y,
            "Scrolled past them, the section tabs must hold at the Inspector's top edge");
    (void)app.view.reachable("sections-tab-general");
    input(Scroll{app.view.center("hierarchy"), {0, 1000}}, CommandSource::pointer);
    require(app.view.box("hierarchy").scroll->offset.y > 0 && app.state.selected == "cube",
            "Hierarchy scrolling must retain the selected item");
    input(Scroll{app.view.center("hierarchy"), {0, -1000}}, CommandSource::pointer);
    app.focus_id("dock-split-main-handle");
    const auto split_before = app.state.dock.root.size;
    input(KeyDown{Key::left});
    require(app.state.dock.root.size == split_before - 8, "Keyboard pane resize must accept the requested step");
    app.resize(default_viewport);
    const auto pointer_split_before = app.state.dock.root.size;
    const auto handle = app.view.center("dock-split-main-handle");
    input(PointerDown{{1}, handle}, CommandSource::pointer);
    input(PointerMove{{1}, {handle.x + 30, handle.y}}, CommandSource::pointer);
    input(PointerUp{{1}, {handle.x + 30, handle.y}}, CommandSource::pointer);
    require(app.state.dock.root.size == pointer_split_before + 30, "Pointer pane resize must retain the drag distance");
    require(app.state.item() == saved && app.state.selected == "cube",
            "Scroll and pane/window resizing must retain edits");
    click("actions");
    click("actions-menu-item-enabled");
    require(app.state.item().enabled && app.state.menu == OpenMenu::none,
            "Menu must route the ordinary toggle command");
    app.focus_id("selected");
    input(KeyDown{Key::f10, {.shift = true}});
    require(app.state.menu == OpenMenu::context, "Shift+F10 must open selected-item actions");
    input(KeyDown{Key::escape});
    require(app.state.menu == OpenMenu::none, "Escape must dismiss without changing item values");
    app.focus_id("selected");
    const auto position = app.view.center("selected");
    input(PointerDown{{1}, position, PointerButton::secondary}, CommandSource::pointer);
    input(PointerUp{{1}, position, PointerButton::secondary}, CommandSource::pointer);
    require(app.state.menu == OpenMenu::context, "Context action must open at the selected item");
    click("item-menu-item-rename");
    require(app.view.focused == app.view.tree->find("name"), "Rename command must focus the retained name editor");
    app.focus_id("selected");
    input(KeyDown{Key::f10, {.shift = true}});
    app.resize({520, 220 + status_bar_height});
    const auto inspector = app.view.box("inspector").border_box;
    input(Scroll{{inspector.origin.x + inspector.size.width - 4, inspector.origin.y + inspector.size.height - 4},
                 {0, 1000}},
          CommandSource::pointer);
    require(app.state.menu == OpenMenu::none, "Scrolling the context anchor away must dismiss its menu");
    app.resize(default_viewport);
    app.focus_id("name");
    record();
    const auto target = take(resolve_target(app.view.inspection, AuthorIdTarget{"hierarchy-item-cube"}));
    const auto semantic = app.view.inspection.elements[target.index].semantic;
    require(semantic && app.view.inspection.semantics.nodes[*semantic].selected == true &&
                app.observed_name("enabled") == "Enabled" && app.observed_checked("enabled") == true &&
                app.observed_name("amount").find("55") != std::string::npos,
            "Shared inspection and semantics must expose selection and edited properties");
    const auto loaded = take(load_replay(take(save_replay(replay.recording()))));
    const auto output = take(play_replay(loaded, app.text));
    require(compare_replay(replay.output(), output).empty() && output.actions.size() == 1 &&
                output.actions.front().action == "select.sphere",
            "Recorded host views and selection action must reproduce through ordinary replay");
    const auto& nodes = output.semantics.back().nodes;
    require(std::any_of(nodes.begin(), nodes.end(),
                        [](const auto& node) {
                            return node.id == "hierarchy-item-cube" && node.selected == true &&
                                   node.name == "Edited cube!";
                        }),
            "Replay must retain the selected item's edited display name");
    for (const auto& [id, value] :
         std::vector<std::pair<std::string, std::string>>{{"enabled", "Enabled"}, {"amount", "55"}})
        require(
            std::any_of(nodes.begin(), nodes.end(),
                        [&](const auto& node) { return node.id == id && node.name.find(value) != std::string::npos; }),
            "Replay must reproduce the accepted enabled and numeric properties");
    std::cout
        << "Inspector: select/edit/return, independent items, rejected staging, input, menus, inspection and replay passed.\n";
}

// Window-free smoke cases. Each builds its own App, so CTest runs them as separate processes; the table order is
// the order a bare `kumihimo_inspector_hierarchy` run uses.
// Fixed-cell placeholder marks where no host glyph rasterizer is available.
struct SnapshotMarks final : GlyphRasterizer {
    std::uint64_t face_revision(FontId font) const override { return font.value == 0 ? 1 : 0; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest& request) override {
        GlyphBitmap bitmap{5, 7, 0, 7, std::vector<std::uint8_t>(35)};
        for (std::size_t i = 0; i < bitmap.coverage.size(); ++i)
            bitmap.coverage[i] = (request.glyph >> (i % 21)) & 1 ? 255 : 0;
        return {std::move(bitmap), {}};
    }
};

// The Performance panel opens beside the Inspector and observes the Inspector's own runtime: a live display that
// refreshes at most every 100 ms, a held display while capture continues, frame selection, stopped capture and a
// cleared history. A stepping clock makes every duration repeatable; no command changes the items or their history.
void performance_smoke() {
    App app;
    SnapshotMarks marks;
    GlyphCache glyphs(marks);
    app.prepare_glyphs(glyphs);
    const auto success = CommandOutcomeStatus::success;
    const auto name = [&](std::string id) { return app.observed(std::move(id)).name; };
    // The number of frames the status reports as recorded.
    const auto recorded = [&] {
        const auto status = name("performance-status");
        const auto of = status.find(" shown of ") + 10;
        return std::stoull(status.substr(of, status.find(' ', of) - of));
    };
    require(!app.view.tree->find("performance") && !app.observing() && !dock_panel_stack(app.state.dock, "performance"),
            "The Performance panel starts closed");
    app.profile({.enabled = true}, std::make_unique<StepClock>(250'000));
    require(app.invoke("dock.show.performance").status == success &&
                app.state.dock.root.panes[1].panels == std::vector<std::string>{"inspector", "performance"} &&
                app.state.dock.root.panes[1].active == "performance" && app.observing() &&
                app.view.tree->find("performance-plot"),
            "Show Performance panel opens it beside the Inspector");
    const auto history = app.state.history.entries.size();
    const auto cached = glyphs.usage().entries; // Before the refresh prepares what it shows.
    require(app.refresh_performance(0) && recorded() > 0 && name("performance-status").starts_with("Capturing. ") &&
                name("performance-status").ends_with("Figures include this panel's own updates.") &&
                name("performance-summary").find("median ") != std::string::npos &&
                app.observed("performance-capture").selected == true,
            "A refresh shows the frames the Inspector's runtime recorded, labelled inclusive");
    // The fonts of the text on screen: fixed cells here, or a --fonts run's faces.
    require(name("performance-fonts-status").ends_with(" shown with 1 face. No missing characters.") &&
                app.observed(ui::table_cell_id("performance-fonts", "0", "face")).value == "Fixed cells" &&
                app.observed(ui::table_cell_id("performance-fonts", "0", "fallback")).value == "0",
            "The panel names the face that supplies the shown text");
    {
        const auto& tree = *app.view.tree;
        const auto first_text = [&](NodeHandle node) {
            while (tree.get(node)->kind != NodeKind::text) node = tree.children(node).front();
            return node;
        };
        const auto title = first_text(*tree.find("performance-fonts-heading"));
        const auto shown = fonts_shown(tree, {{title, {}, {{1}, {6}}, {{{1}, 3, false}, {{6}, 2, true}}, {0, 4}}},
                                       {{{1}, "Inter 400"}, {{6}, "Noto Sans JP 400"}});
        require(shown.faces == std::vector<FontsShown::Face>{{"Inter 400", 3, 0}, {"Noto Sans JP 400", 2, 2}} &&
                    fonts_status(shown) == "1 text shown with 2 faces. 2 missing characters, first U+0046 in "
                                           "performance-fonts-heading.",
                "Faces count their fallback glyphs, and a missing character is named with its element");
    }
    const auto glyph_work = [&](const char* kind, const char* column) {
        return *app.observed(ui::table_cell_id("performance-glyph-work", kind, column)).value;
    };
    require(glyph_work("glyph_misses", "highest") != "0" && glyph_work("atlas_pages", "latest") == "1" &&
                glyph_work("atlas_bytes", "latest") == "64 KiB" &&
                glyph_work("cached_glyphs", "latest") == std::to_string(cached),
            "The panel shows what preparing the shown text took from the glyph cache and placed in the atlas");
    const auto first = recorded();
    require(!app.refresh_performance(.05), "The display refreshes at most every 100 ms");
    require(app.refresh_performance(.1) && recorded() > first, "A later refresh shows newer frames, its own included");

    // Pausing holds the shown frames while the profiler keeps recording, such as an item edit's; resuming shows them.
    app.action("performance-pause");
    const auto held = recorded();
    require(app.invoke("item.enabled").status == success, "An item edit runs beside the panel");
    require(app.observed("performance-pause").selected == true && !app.observing() && !app.refresh_performance(1) &&
                recorded() == held && name("performance-status").starts_with("Capturing, display paused."),
            "A paused display holds its frames");
    app.action("performance-pause");
    require(recorded() > held + 1 && app.observing(), "Resuming shows the frames recorded meanwhile");

    // Selection steps through the shown frames and details the selected one.
    require(name("performance-selected") == "No frame selected" &&
                name("performance-detail-empty").starts_with("Select"),
            "Nothing is selected at first");
    app.action("performance-latest");
    const auto latest = std::stoull(name("performance-selected").substr(6));
    app.action("performance-older");
    const auto older = std::to_string(latest - 1);
    require(name("performance-selected") == "Frame " + older + " selected" &&
                name("performance-detail-title").starts_with("Frame " + older + ": ") &&
                app.view.tree->find(ui::table_cell_id("performance-stages", "layout", "stage")) &&
                name("performance-plot-summary")
                    .ends_with("Selected " + older + ": CPU update " +
                               *app.observed(ui::table_cell_id("performance-frames", older, "cpu")).value),
            "Older selects the frame before the newest, marked in the plot and detailed with its stages");

    // Stopping capture records nothing more; Clear drops the history and the selection.
    app.action("performance-capture");
    (void)app.refresh_performance(2);
    const auto stopped = recorded();
    require(app.invoke("item.enabled").status == success, "An item edit runs beside the panel");
    (void)app.refresh_performance(3);
    require(app.observed("performance-capture").selected == false && recorded() == stopped &&
                name("performance-status").starts_with("Capture stopped."),
            "Stopped capture records no frames");
    app.action("performance-clear");
    require(name("performance-status") ==
                    "Capture stopped. 0 frames shown of 0 recorded. Figures include this panel's own updates." &&
                name("performance-selected") == "No frame selected" && !app.observed("performance-older").enabled,
            "Clear empties the shown history and the selection");
    require(app.state.history.entries.size() == history + 2, "Only the two item edits enter the history");

    // Reset panel layout closes the panel.
    require(app.invoke("dock.reset").status == success && !app.view.tree->find("performance") && !app.observing(),
            "Reset panel layout closes the Performance panel");
    std::cout << "Inspector Performance panel: open, live refresh, pause, selection, stopped capture, clear and reset "
                 "passed.\n";
}
struct SmokeCase {
    std::string_view name;
    void (*run)();
};
constexpr std::array smoke_cases{
    SmokeCase{"transition", transition_smoke},
    SmokeCase{"sections", sections_smoke},
    SmokeCase{"items-grid", items_grid_smoke},
    SmokeCase{"help", help_smoke},
    SmokeCase{"notes", notes_smoke},
    SmokeCase{"placement", placement_smoke},
    SmokeCase{"toolbar", toolbar_smoke},
    SmokeCase{"menu-bar", menu_bar_smoke},
    SmokeCase{"scale", scale_smoke},
    SmokeCase{"position", position_smoke},
    SmokeCase{"scrub", scrub_smoke},
    SmokeCase{"history", history_smoke},
    SmokeCase{"label", label_smoke},
    SmokeCase{"reorder", reorder_smoke},
    SmokeCase{"color-drop", color_drop_smoke},
    SmokeCase{"multiple-selection", multiple_selection_smoke},
    SmokeCase{"search", search_smoke},
    SmokeCase{"check", check_smoke},
    SmokeCase{"notice", notice_smoke},
    SmokeCase{"notice-motion", notice_motion_smoke},
    SmokeCase{"status-bar", status_bar_smoke},
    SmokeCase{"breadcrumb", breadcrumb_smoke},
    SmokeCase{"palette", palette_smoke},
    SmokeCase{"dock", dock_smoke},
    SmokeCase{"panels", panels_smoke},
    SmokeCase{"performance", performance_smoke},
    SmokeCase{"visibility", visibility_smoke},
    SmokeCase{"shadows", shadows_smoke},
    SmokeCase{"purpose", purpose_smoke},
    SmokeCase{"material", material_smoke},
    SmokeCase{"texture", texture_smoke},
    SmokeCase{"color", color_smoke},
    SmokeCase{"appearance", appearance_smoke},
    SmokeCase{"gradient-card", gradient_card_smoke},
    SmokeCase{"metal-sheen", metal_sheen_smoke},
    SmokeCase{"analytic-fill", analytic_fill_smoke},
    SmokeCase{"shadow-card", shadow_card_smoke},
    SmokeCase{"stacking", stacking_smoke},
    SmokeCase{"inset-name", inset_name_smoke},
    SmokeCase{"outline", outline_smoke},
    SmokeCase{"edit-rejection", edit_rejection_smoke},
    SmokeCase{"composition", composition_smoke},
    SmokeCase{"clipboard", clipboard_smoke},
    SmokeCase{"cut", cut_smoke},
    SmokeCase{"workflow", workflow_smoke},
};

void smoke() {
    for (const auto& smoke_case : smoke_cases) smoke_case.run();
}

int smoke_case(std::string_view name) {
    const auto found = std::find_if(smoke_cases.begin(), smoke_cases.end(),
                                    [&](const SmokeCase& smoke_case) { return smoke_case.name == name; });
    require(found != smoke_cases.end(), ("Unknown smoke case '" + std::string(name) + "'").c_str());
    found->run();
    return 0;
}

// CTest registers one entry per case; this check fails when that list and the table disagree, so a case cannot
// silently stop running.
int smoke_cases_registered(std::span<char* const> names) {
    std::set<std::string_view> registered;
    for (const auto* name : names) {
        require(registered.insert(name).second, ("Smoke case '" + std::string(name) + "' is registered twice").c_str());
        require(std::any_of(smoke_cases.begin(), smoke_cases.end(),
                            [&](const SmokeCase& smoke_case) { return smoke_case.name == name; }),
                ("Unknown smoke case '" + std::string(name) + "'").c_str());
    }
    for (const auto& smoke_case : smoke_cases)
        require(registered.contains(smoke_case.name),
                ("Smoke case '" + std::string(smoke_case.name) + "' is not registered").c_str());
    std::cout << "All " << smoke_cases.size() << " Inspector smoke cases are registered.\n";
    return 0;
}

// Window-free snapshot scenarios. Each drives the ordinary App, then records its accepted view and host focus
// through a ReplaySession, so the bundle's offscreen run reproduces what the scenario left on screen.
// Scroll offsets and hover/press state reach the bundle only through the recorded document and styles.
class SnapshotRecorder {
public:
    explicit SnapshotRecorder(App& app, ReplayAnimation animation = ReplayAnimation::fixed,
                              const reference_fonts::Fonts* fonts = nullptr)
        : app_(app), session_(take(ReplaySession::open(initial(app, animation, fonts), app.text))) {}
    void record() {
        (void)take(session_.apply(app_.recorded_view()));
        if (const auto id = app_.focused_id()) (void)take(session_.apply(ReplayFocus{AuthorIdTarget{*id}}));
    }
    void resize(Size size) {
        app_.resize(size);
        (void)take(session_.apply(ReplayResize{size}));
    }
    void tick(std::chrono::microseconds time) { (void)take(session_.apply(ReplayTick{time})); }
    template<class Event> void input(Event event, CommandSource source = CommandSource::keyboard) {
        app_.input({++time_, std::move(event)}, source);
    }
    void click(std::string_view id, Modifiers modifiers = {}) {
        const auto point = app_.view.reachable(id);
        input(PointerDown{{1}, point, PointerButton::primary, modifiers}, CommandSource::pointer);
        input(PointerUp{{1}, point, PointerButton::primary, modifiers}, CommandSource::pointer);
    }
    const ReplaySession& session() const { return session_; }

private:
    static ReplayRecording initial(const App& app, ReplayAnimation animation, const reference_fonts::Fonts* fonts) {
        ReplayRecording recording;
        recording.context = app.context;
        recording.viewport = app.viewport;
        recording.environment.animation = animation;
        if (fonts) recording.environment.text = fonts->declared;
        recording.document = app.view.tree->document();
        recording.styles.assign(app.view.styles.begin(), app.view.styles.end());
        return recording;
    }
    App& app_;
    ReplaySession session_;
    std::chrono::microseconds time_{};
};

struct SnapshotScenario {
    std::string_view name;
    std::string_view summary;
    void (*run)(App&, SnapshotRecorder&);
    ReplayAnimation animation = ReplayAnimation::fixed;
    bool capture_all_generations = false;
};
constexpr SnapshotScenario snapshot_scenarios[] = {
    {"initial", "Launch state", [](App&, SnapshotRecorder&) {}},
    {"performance",
     "Performance panel in a 960x864 window over frames recorded with a fixed 0.25 ms clock step, the frame before "
     "the newest selected",
     [](App& app, SnapshotRecorder& recorder) {
         recorder.resize({960, 812 + status_bar_height + menu_bar_height});
         app.profile({.enabled = true}, std::make_unique<StepClock>(250'000));
         recorder.click("hierarchy-item-sphere");
         recorder.click("hierarchy-item-cube");
         (void)app.invoke("dock.show.performance");
         (void)app.refresh_performance(0);
         app.action("performance-latest");
         app.action("performance-older");
     }},
    {"fonts",
     "Performance panel without recorded frames, listing the faces of the shown text with Camera renamed to Japanese",
     [](App& app, SnapshotRecorder& recorder) {
         recorder.resize({960, 830 + status_bar_height + menu_bar_height});
         app.action("hierarchy-item-camera");
         app.action("tool-rename");
         app.input({0us, KeyDown{Key::a, {.control = true}}});
         app.input({0us, kumihimo::TextInput{"\xe5\xb1\x8b\xe4\xb8\x8a\xe3\x82\xab\xe3\x83\xa1\xe3\x83\xa9"}});
         (void)app.invoke("dock.show.performance");
         (void)app.refresh_performance(0);
     }},
    {"shadows-motion", "Cast shadows Switch halfway through turning off",
     [](App& app, SnapshotRecorder& recorder) {
         app.action("sections-tab-display");
         recorder.record();
         app.action("shadows");
         recorder.record();
         recorder.tick(90ms);
     },
     ReplayAnimation::clock},
    {"items-grid", "Items table with an inline name edit",
     [](App&, SnapshotRecorder& recorder) {
         recorder.click("sections-tab-items");
         recorder.record();
         recorder.click("items-enabled-sphere");
         recorder.click(ui::table_cell_id("items", "cube", "name"));
         recorder.input(KeyDown{Key::a, {.control = true}});
         recorder.input(kumihimo::TextInput{"Renamed cube"});
         recorder.record();
     }},
    {"edit-name", "Sphere selected from the Hierarchy, its name replaced while the name editor keeps focus",
     [](App& app, SnapshotRecorder& recorder) {
         recorder.click("hierarchy-item-sphere");
         app.focus_id("name");
         recorder.input(KeyDown{Key::a, {.control = true}});
         recorder.input(kumihimo::TextInput{"Edited sphere"});
     }},
    {"ime", "Japanese preedit open at the end of the name editor",
     [](App& app, SnapshotRecorder& recorder) {
         app.focus_id("name");
         recorder.input(KeyDown{Key::end});
         app.ime({ImeStep::Kind::start});
         app.ime({ImeStep::Kind::update, "\xe3\x81\xab\xe3\x81\xbb\xe3\x82\x93\xe3\x81\x94", 12}); // nihongo
     }},
    {"multi-select",
     "Cube through Light selected with Shift+click in a 960x624 window, then Extra 1 added with Control+click and shown",
     [](App&, SnapshotRecorder& recorder) {
         // Extra 1 lies below the default window's Hierarchy; bundles carry no scroll offsets.
         recorder.resize({960, 600 + status_bar_height});
         recorder.click("hierarchy-item-light", {.shift = true});
         recorder.click("hierarchy-item-extra1", {.control = true});
     }},
    {"search", "Hierarchy filtered by typing 'extra 1' into the focused search box",
     [](App&, SnapshotRecorder& recorder) {
         recorder.input(KeyDown{Key::f, {.control = true}});
         recorder.input(kumihimo::TextInput{"extra 1"});
     }},
    {"palette", "Command palette opened with Ctrl+Shift+P, filtered by 'toggle', with the second match active",
     [](App&, SnapshotRecorder& recorder) {
         recorder.input(KeyDown{Key::p, {.shift = true, .control = true}});
         recorder.input(kumihimo::TextInput{"toggle"});
         recorder.input(KeyDown{Key::down});
     }},
    {"menu-bar", "Menu bar entered with F10, moved to Item with Right and opened with Down, Toggle enabled focused",
     [](App&, SnapshotRecorder& recorder) {
         recorder.input(KeyDown{Key::f10});
         recorder.input(KeyDown{Key::right});
         recorder.input(KeyDown{Key::down});
         recorder.input(KeyDown{Key::down});
     }},
    {"submenu",
     "View > Panels submenu opened with F10, Right, Right, Down, Down, Down and Right, Show Hierarchy panel focused",
     [](App&, SnapshotRecorder& recorder) {
         recorder.input(KeyDown{Key::f10});
         recorder.input(KeyDown{Key::right});
         recorder.input(KeyDown{Key::right});
         recorder.input(KeyDown{Key::down});
         recorder.input(KeyDown{Key::down});
         recorder.input(KeyDown{Key::down});
         recorder.input(KeyDown{Key::right});
     }},
    {"display", "Display section tab with the Visibility choices",
     [](App& app, SnapshotRecorder&) { app.action("sections-tab-display"); }},
    {"material", "Material field in a 960x624 window filtered by typing 'metal', with Painted metal active",
     [](App& app, SnapshotRecorder& recorder) {
         // A taller window shows the whole Display card and the list below it; bundles carry no scroll offsets.
         recorder.resize({960, 600 + status_bar_height});
         app.action("sections-tab-display");
         app.focus_id("material");
         recorder.input(kumihimo::TextInput{"metal"});
         recorder.input(KeyDown{Key::down});
     }},
    {"texture", "Cube's texture chosen with Browse through the scenario's file chooser, then edited to a missing file",
     [](App& app, SnapshotRecorder& recorder) {
         // The window-free chooser answers with a fixture file; the Windows host opens its own.
         app.file_dialog = [](const ui::FileDialogRequest&) -> Result<std::optional<std::string>> {
             return {std::optional<std::string>("textures/brick.png"), {}};
         };
         recorder.resize({960, 600 + status_bar_height});
         app.action("sections-tab-display");
         recorder.click("texture-browse");
         app.open_file_dialog();
         recorder.record();
         app.focus_id("texture-path");
         for (int i = 0; i < 3; ++i) recorder.input(KeyDown{Key::backspace});
         recorder.input(kumihimo::TextInput{"jpg"});
     }},
    {"row-drag", "Cube's row dragged and held over the lower half of the Light row, with its name beside the pointer",
     [](App& app, SnapshotRecorder& recorder) {
         const auto light = app.view.box("hierarchy-item-light").border_box;
         recorder.input(PointerDown{{1}, app.view.reachable("hierarchy-item-cube")}, CommandSource::pointer);
         recorder.input(
             PointerMove{{1}, {light.origin.x + light.size.width / 2, light.origin.y + light.size.height * .8f}},
             CommandSource::pointer);
     }},
    {"color-drag", "Cube's tinted Display color dragged from its swatch and held over the Light row",
     [](App& app, SnapshotRecorder& recorder) {
         app.action("sections-tab-display");
         app.focus_id("display-color");
         recorder.input(KeyDown{Key::down, {.alt = true}});
         for (int step = 0; step < 12; ++step) recorder.input(KeyDown{Key::right});
         for (int step = 0; step < 6; ++step) recorder.input(KeyDown{Key::up});
         recorder.input(KeyDown{Key::enter});
         recorder.input(PointerDown{{1}, app.view.reachable("display-color")}, CommandSource::pointer);
         recorder.input(PointerMove{{1}, app.view.center("hierarchy-item-light")}, CommandSource::pointer);
     }},
    {"dock-drag", "Inspector tab dragged and held near the bottom of the Hierarchy, previewing a split below it",
     [](App& app, SnapshotRecorder& recorder) {
         const auto area = app.view.box("dock-stack-left").border_box;
         recorder.input(PointerDown{{1}, app.view.reachable("dock-stack-right-tab-inspector")}, CommandSource::pointer);
         recorder.input(PointerMove{{1}, {area.origin.x + area.size.width / 2, area.origin.y + area.size.height - 20}},
                        CommandSource::pointer);
     }},
    {"docked", "Inspector dropped below the Hierarchy, then the Inspector tab focused",
     [](App& app, SnapshotRecorder& recorder) {
         const auto area = app.view.box("dock-stack-left").border_box;
         const Point below{area.origin.x + area.size.width / 2, area.origin.y + area.size.height - 20};
         recorder.input(PointerDown{{1}, app.view.reachable("dock-stack-right-tab-inspector")}, CommandSource::pointer);
         recorder.input(PointerMove{{1}, below}, CommandSource::pointer);
         recorder.input(PointerUp{{1}, below}, CommandSource::pointer);
         app.focus_id("dock-stack-stack-1-tab-inspector");
     }},
    {"tabbed", "Hierarchy dropped onto the Inspector's tabs, so both share one panel group showing the Hierarchy",
     [](App& app, SnapshotRecorder& recorder) {
         const auto tabs = app.view.center("dock-stack-right-list");
         recorder.input(PointerDown{{1}, app.view.reachable("dock-stack-left-tab-hierarchy")}, CommandSource::pointer);
         recorder.input(PointerMove{{1}, tabs}, CommandSource::pointer);
         recorder.input(PointerUp{{1}, tabs}, CommandSource::pointer);
     }},
    {"panel-closed", "Inspector closed from its tab, leaving the workspace to the Hierarchy",
     [](App& app, SnapshotRecorder& recorder) {
         app.focus_id("dock-stack-right-tab-inspector");
         recorder.input(KeyDown{Key::delete_key});
     }},
    {"check-collecting", "Check items collecting its items, with a Spinner on its fourth step above Cancel",
     [](App& app, SnapshotRecorder&) {
         (void)app.invoke("check.start");
         app.advance(0);
         app.advance(3 * ui::spinner_step_seconds + .05);
     }},
    {"check", "Check items run from the palette and advanced to 8 of 17 items, with progress below the Hierarchy",
     [](App& app, SnapshotRecorder&) {
         (void)app.invoke("check.start");
         app.advance(0);
         app.advance(check_collect_seconds + 8 * check_step_seconds + .01);
     }},
    {"check-done", "Finished item check after Cube was hidden, listing Cube casting shadows while hidden",
     [](App& app, SnapshotRecorder&) {
         (void)app.invoke("visibility.hidden");
         (void)app.invoke("check.start");
         app.advance(0);
         app.advance(10);
     }},
    {"notices", "Reset after Cube was turned off, then a rejected Scale draft: a result notice above an error notice",
     [](App& app, SnapshotRecorder&) {
         (void)app.invoke("item.enabled");
         (void)app.invoke("item.reset");
         app.focus_id("scale");
         app.input({0us, KeyDown{Key::a, {.control = true}}});
         app.input({0us, kumihimo::TextInput{"2,5"}});
         app.input({0us, KeyDown{Key::enter}});
     }},
    {"notice-motion", "A Reset notice fading in and out, with its visual exit after Dismiss",
     [](App& app, SnapshotRecorder& recorder) {
         app.action("enabled");
         app.action("tool-reset");
         recorder.record();
         recorder.tick(90ms);
         recorder.tick(200ms);
         app.action("notices-result-dismiss");
         recorder.record();
         recorder.tick(275ms);
         recorder.tick(360ms);
     },
     ReplayAnimation::clock, true},
    {"long-names", "Camera renamed to a long Japanese and Latin name in a 492x384 window, cut by its row and its path",
     [](App& app, SnapshotRecorder& recorder) {
         recorder.resize({492, 360 + status_bar_height});
         app.action("hierarchy-item-camera");
         app.action("tool-rename");
         app.input({0us, KeyDown{Key::a, {.control = true}}});
         app.input({0us, kumihimo::TextInput{"\xe5\xb1\x8b\xe4\xb8\x8a\xe3\x82\xab\xe3\x83\xa1\xe3\x83\xa9 "
                                             "rooftop camera with a wide office view"}});
     }},
    {"narrow", "Smallest supported 492x384 window with wrapped Inspector controls",
     [](App&, SnapshotRecorder& recorder) { recorder.resize({492, 360 + status_bar_height}); }},
};

std::string snapshot_usage() {
    std::string usage =
        "Usage: kumihimo_inspector_hierarchy [--native [--layout <file>] | --native-smoke | --clipboard-smoke |\n"
        "                                    --snapshot <scenario> <directory> [--explain-layout] |\n"
        "                                    --capabilities <scenario> <file> | --semantic-diff <scenario> <file> |\n"
        "                                    --export <scenario> <directory> |\n"
        "                                    --invoke <scenario> <command> <directory> | --smoke <case> |\n"
        "                                    --smoke-cases <case>... | --snapshot-scenarios <scenario>... |\n"
        "                                    --benchmark --help]\n"
        "--snapshot, --export, --invoke, --native and --benchmark take --fonts <builtin | profile> at the end: the pinned real\n"
        "fonts instead of fixed cells. profile needs a build with KUMIHIMO_BUILD_FONTS=ON.\n"
        "--native opens with the panel layout it was closed with, which it keeps in\n"
        "%LOCALAPPDATA%\\Kumihimo\\inspector-layout.json, or in the file that --layout names.\n"
        "Smoke cases:";
    for (const auto& smoke_case : smoke_cases) usage += " " + std::string(smoke_case.name);
    usage += "\nSnapshot scenarios:\n";
    for (const auto& scenario : snapshot_scenarios)
        usage += "  " + std::string(scenario.name) + ": " + std::string(scenario.summary) + "\n";
    return usage;
}

const SnapshotScenario* find_scenario(std::string_view name) {
    const auto scenario = std::find_if(std::begin(snapshot_scenarios), std::end(snapshot_scenarios),
                                       [&](const SnapshotScenario& entry) { return entry.name == name; });
    if (scenario != std::end(snapshot_scenarios)) return scenario;
    std::cerr << "Unknown snapshot scenario '" << name << "'.\n" << snapshot_usage();
    return nullptr;
}

kumihimo::benchmark::Counters benchmark_counts(const App& app) {
    return {{"scene_items", app.state.items.size()},
            {"document_nodes", app.view.tree->size()},
            {"layout_boxes", app.view.layout->boxes.size()},
            {"semantic_entries", app.view.inspection.semantics.nodes.size()},
            {"draw_commands", app.view.paint.commands.size()},
            {"viewport_width", static_cast<std::size_t>(app.viewport.width)},
            {"viewport_height", static_cast<std::size_t>(app.viewport.height)}};
}

kumihimo::benchmark::Counters benchmark_name_edit(kumihimo::benchmark::Sample& sample, std::size_t extra_items,
                                                  const reference_fonts::Fonts* fonts, bool mixed = false) {
    const reference_fonts::BenchmarkFonts timed(fonts, sample.profiler);
    App app(extra_items, sample.profiler, timed);
    if (mixed) mix_text(app);
    const auto edits = app.state.history.cursor;
    app.focus_id("name");
    app.input({1us, KeyDown{Key::a, {.control = true}}});
    const std::string name = mixed ? "\xe7\xab\x8b\xe6\x96\xb9\xe4\xbd\x93 Cube" : "Edited cube"; // Rippotai: cube.
    const auto before = app.view.commands.generation();
    sample.time([&] { app.input({2us, kumihimo::TextInput{name}}); });
    require(app.state.item().name.text == name && app.observed("name").value == name && app.focused_on("name") &&
                app.state.history.cursor == edits + 1 && app.view.commands.generation() > before,
            "Benchmark name edit must publish the new value, retain focus and add one history entry");
    auto counts = benchmark_counts(app);
    counts.emplace("edited_items", 1);
    return counts;
}

kumihimo::benchmark::Counters benchmark_narrow_resize(kumihimo::benchmark::Sample& sample,
                                                      const reference_fonts::Fonts* fonts, bool mixed = false) {
    const reference_fonts::BenchmarkFonts timed(fonts, sample.profiler);
    App app(default_extra_items, sample.profiler, timed);
    if (mixed) mix_text(app);
    const auto name = app.observed("name").value;
    constexpr Size narrow{492, 384};
    const auto before = app.view.commands.generation();
    sample.time([&] { app.resize(narrow); });
    require(app.view.box("application").border_box.size == narrow && app.view.commands.generation() > before &&
                app.observed("name").value == name,
            "Benchmark resize must publish the narrow Cube view");
    return benchmark_counts(app);
}

int run_benchmark(std::span<char*> args, const reference_fonts::Fonts* fonts) {
    using kumihimo::benchmark::Sample;
    using kumihimo::benchmark::Workload;
    const std::array workloads{
        Workload{"launch", "Construct the Inspector and publish its initial view",
                 [=](Sample& sample) {
                     const reference_fonts::BenchmarkFonts timed(fonts, sample.profiler);
                     auto app = sample.time([&] { return App(default_extra_items, sample.profiler, timed); });
                     require(app.state.selected == "cube" && app.observed("name").value == "Cube" &&
                                 !app.view.paint.commands.empty(),
                             "Benchmark launch must publish the initial Cube view");
                     return benchmark_counts(app);
                 }},
        Workload{"name-edit", "Commit one name edit in the 17-item Inspector",
                 [=](Sample& sample) { return benchmark_name_edit(sample, default_extra_items, fonts); }},
        Workload{"name-edit-mixed", "Commit a Japanese and Latin name where every item has one",
                 [=](Sample& sample) { return benchmark_name_edit(sample, default_extra_items, fonts, true); }},
        Workload{"name-edit-128", "Commit the same name edit in a 128-item Inspector",
                 [=](Sample& sample) {
                     constexpr std::size_t initial_items = 5;
                     auto counts = benchmark_name_edit(sample, 128 - initial_items, fonts);
                     require(counts.at("scene_items") == 128, "Benchmark scene must have 128 items");
                     return counts;
                 }},
        Workload{"hover", "Move the pointer from the Cube row to the Sphere row of the 17-item Inspector",
                 [=](Sample& sample) {
                     const reference_fonts::BenchmarkFonts timed(fonts, sample.profiler);
                     App app(default_extra_items, sample.profiler, timed);
                     const auto style = [&](std::string_view id) -> const ResolvedStyle& {
                         return app.view.styles[app.view.tree->find(id)->index];
                     };
                     const auto idle = style("hierarchy-item-sphere").background;
                     app.input({0us, PointerMove{{1}, app.view.center("hierarchy-item-cube")}}, CommandSource::pointer);
                     const auto sphere = app.view.center("hierarchy-item-sphere");
                     const auto* tree = app.view.tree;
                     const auto generation = app.view.commands.generation();
                     sample.time([&] { app.input({1us, PointerMove{{1}, sphere}}, CommandSource::pointer); });
                     require(app.view.tree == tree && app.view.commands.generation() == generation &&
                                 style("hierarchy-item-sphere").background != idle && app.state.selected == "cube",
                             "Benchmark hover must restyle the Sphere row within the accepted tree");
                     return benchmark_counts(app);
                 }},
        Workload{"narrow-resize", "Resize the Inspector from its default viewport to 492 x 384",
                 [=](Sample& sample) { return benchmark_narrow_resize(sample, fonts); }},
        Workload{"narrow-resize-mixed", "The same resize with Japanese and Latin names and wrapping notes",
                 [=](Sample& sample) { return benchmark_narrow_resize(sample, fonts, true); }},
        Workload{"layout", "Compute full layout for the initial resolved Inspector tree",
                 [=](Sample& sample) {
                     App app(default_extra_items, nullptr, fonts);
                     std::vector<Point> offsets(app.view.tree->size());
                     for (const auto& box : app.view.layout->boxes)
                         if (box.scroll) offsets[box.node.index] = box.scroll->offset;
                     // Counts the measurements one pass asks of the Inspector's text service.
                     struct Counting final : TextShaper {
                         TextShaper& text;
                         std::size_t measured = 0;
                         explicit Counting(TextShaper& text) : text(text) {}
                         Result<TextMetrics> measure(std::string_view value, const TextStyle& style,
                                                     const TextConstraints& constraints) override {
                             ++measured;
                             return text.measure(value, style, constraints);
                         }
                         Result<GlyphRun> shape(std::string_view value, const TextStyle& style,
                                                const TextConstraints& constraints) override {
                             return text.shape(value, style, constraints);
                         }
                     } counting(app.text);
                     const LayoutInput input{app.view.tree, app.view.styles, app.viewport, &counting, offsets};
                     const auto layout = take(sample.time([&] { return compute_layout(input); }));
                     require(layout == *app.view.layout, "Benchmark layout must match the accepted Inspector layout");
                     auto counts = benchmark_counts(app);
                     counts.emplace("text_measurements", counting.measured);
                     return counts;
                 }},
        Workload{"replay", "Play the Inspector edit-name snapshot recording in memory",
                 [=](Sample& sample) {
                     App app(default_extra_items, nullptr, fonts);
                     SnapshotRecorder recorder(app, ReplayAnimation::fixed, fonts);
                     find_scenario("edit-name")->run(app, recorder);
                     recorder.record();
                     const auto& recording = recorder.session().recording();
                     const auto output = take(sample.time([&] { return play_replay(recording, app.text); }));
                     require(output == recorder.session().output() && app.observed("name").value == "Edited sphere",
                             "Benchmark replay must reproduce the incremental edit-name recording");
                     auto counts = benchmark_counts(app);
                     counts.emplace("replay_steps", recording.steps.size());
                     counts.emplace("replay_generations", output.generations.size());
                     return counts;
                 }},
        Workload{
            "cpu-render", "Capture the initial Inspector paint list at device scale 1",
            [fonts, reference = std::optional<CapturedImage>{}](Sample& sample) mutable {
                App app(default_extra_items, nullptr, fonts);
                SnapshotMarks marks;
                GlyphCache cache(fonts ? *fonts->rasterizer : static_cast<GlyphRasterizer&>(marks));
                CpuFrameCapture frames(&cache);
                frames.set_profiler(sample.profiler);
                const CaptureRequest request{app.view.commands.generation(), app.viewport, 1,
                                             take(capture_extent(app.viewport, 1)), &app.view.paint};
                // A profiled capture is one frame of its own, since no runtime call opens one around it.
                auto image = take(sample.time([&] {
                    if (sample.profiler) sample.profiler->begin();
                    auto captured = frames.capture(request);
                    if (sample.profiler) sample.profiler->end(FrameOutcome::unchanged);
                    return captured;
                }));
                const auto pixels = static_cast<std::size_t>(request.extent.width) * request.extent.height;
                require(image.extent == request.extent && image.pixels.size() == pixels * 4 && image.pixels[3] == 255,
                        "Benchmark CPU capture must render the full Inspector target");
                require(!reference || *reference == image, "Benchmark CPU capture pixels varied between iterations");
                if (!reference) reference = std::move(image);
                auto counts = benchmark_counts(app);
                counts.emplace("output_pixels", pixels);
                counts.emplace("device_scale", 1);
                return counts;
            },
            "cpu-scalar", fonts ? std::string_view(fonts->glyphs) : "synthetic-fixture"},
    };
    const auto service = fonts ? fonts->backend.name + " " + fonts->backend.version : "inspector-cell-text";
    return kumihimo::benchmark::run(args, {"kumihimo_inspector_hierarchy", service, workloads});
}

// With explain_layout, layout.json also records why each box has its size, for kumihimo_snapshot explain.
void write_bundle(App& app, const SnapshotScenario& scenario, SnapshotRecorder& recorder, const std::string& directory,
                  const reference_fonts::Fonts* fonts, bool explain_layout = false) {
    recorder.record();
    const auto& recording = recorder.session().recording();
#ifdef _WIN32
    // Readable fixed-cell coverage from installed Windows fonts; images depend on those fonts.
    settings_native::Glyphs cells;
    cells.cells = inspector_text::cells;
    const std::string glyph_identity = "win32-gdi-fixed-cell";
#else
    SnapshotMarks cells;
    const std::string glyph_identity = "synthetic-fixture";
#endif
    GlyphCache cache(fonts ? *fonts->rasterizer : static_cast<GlyphRasterizer&>(cells));
    CpuFrameCapture frames(&cache);
    auto run = take(run_offscreen({&recording, &app.text, frames.backend(), &frames, explain_layout}));
    if (fonts)
        for (const auto& generation : run.output.generations) reference_fonts::require_glyphs(generation.paint);
    SnapshotOptions options{.producer = "kumihimo_inspector_hierarchy",
                            .scenario = std::string(scenario.name),
                            .text_service = fonts ? fonts->service : "inspector-cell-text",
                            .font_backend = fonts ? std::optional(fonts->backend) : std::nullopt,
                            .glyphs = fonts ? fonts->glyphs : glyph_identity};
    if (scenario.capture_all_generations) {
        options.generations.resize(run.output.generations.size());
        std::iota(options.generations.begin(), options.generations.end(), std::size_t{0});
    }
    const auto bundle = take(build_snapshot_bundle(recording, run, options));
    if (const auto written = write_snapshot_bundle(bundle, directory); !written.empty())
        (void)take(Result<int>{std::nullopt, written});
    std::cout << "Inspector snapshot '" << scenario.name << "' written to " << directory << ":\n";
    for (const auto& file : bundle.files) std::cout << "  " << file.path << '\n';
}

int snapshot(std::string_view name, const std::string& directory, const reference_fonts::Fonts* fonts,
             bool explain_layout = false) {
    const auto* scenario = find_scenario(name);
    if (!scenario) return 2;
    App app(default_extra_items, nullptr, fonts);
    SnapshotRecorder recorder(app, scenario->animation, fonts);
    scenario->run(app, recorder);
    write_bundle(app, *scenario, recorder, directory, fonts, explain_layout);
    return 0;
}

// An agent's command request: run the scenario, then the command through the palette with the agent
// source, as a person choosing its row does, and write the resulting screen as a bundle. A command the
// palette does not list, or lists as disabled, prints why and writes nothing.
int invoke(std::string_view name, std::string_view command, const std::string& directory,
           const reference_fonts::Fonts* fonts) {
    const auto* scenario = find_scenario(name);
    if (!scenario) return 2;
    App app(default_extra_items, nullptr, fonts);
    SnapshotRecorder recorder(app, scenario->animation, fonts);
    scenario->run(app, recorder);
    const auto outcome = app.invoke(command);
    if (outcome.status != CommandOutcomeStatus::success) {
        std::cerr << "Inspector command '" << command << "' was not run after '" << scenario->name << "':\n";
        for (const auto& diagnostic : outcome.diagnostics)
            std::cerr << "  " << diagnostic.code << " at " << diagnostic.path << ": " << diagnostic.message << '\n';
        return 1;
    }
    std::cout << "Inspector command '" << command << "' ran from the palette after '" << scenario->name << "'.\n";
    write_bundle(app, *scenario, recorder, directory, fonts);
    return 0;
}

// What this window-free adapter offers an agent: scenario bundles for the tree and frames, palette
// commands run after a scenario, and bundle comparison through kumihimo_snapshot. It injects no other
// input, so those operations are reported as not declared; the commands and targets describe the
// scenario's final generation.
const CapabilityDeclaration snapshot_operations[] = {
    {.operation = CapabilityOperation::invoke_command,
     .entry_point = "kumihimo_inspector_hierarchy --invoke <scenario> <command> <directory>",
     .request = "inspector-palette-command",
     .result = "kumihimo-snapshot-bundle/1"},
    {.operation = CapabilityOperation::inspect_tree,
     .entry_point = "kumihimo_inspector_hierarchy --snapshot <scenario> <directory>",
     .request = "inspector-scenario",
     .result = "kumihimo-snapshot-bundle/1"},
    {.operation = CapabilityOperation::capture_frame,
     .entry_point = "kumihimo_inspector_hierarchy --snapshot <scenario> <directory>",
     .request = "inspector-scenario",
     .result = "kumihimo-snapshot-bundle/1"},
    {.operation = CapabilityOperation::compare_snapshots,
     .entry_point = "kumihimo_snapshot diff <before> <after>",
     .request = "kumihimo-snapshot-bundle/1",
     .result = "kumihimo-snapshot-diff/1"},
};

// The accepted view's semantics in the Inspector's command generation, with host focus.
SemanticSnapshot accepted_semantics(App& app) {
    const auto& view = app.view;
    const auto focused = app.view.focused;
    return take(capture_semantics({view.tree, view.styles, view.layout, focused}, view.commands.generation()));
}

void write_file(const std::string& file, const std::string& contents, std::string_view what) {
    const auto parent = std::filesystem::path(file).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << contents;
    out.close();
    require(static_cast<bool>(out), ("Could not write the " + std::string(what)).c_str());
}

// The manifest of the scenario's final generation, from that generation's semantics.
void write_capabilities(App& app, const SnapshotScenario& scenario, const SemanticSnapshot& semantics,
                        const std::string& file) {
    const auto manifest = take(
        capture_capabilities({"kumihimo_inspector_hierarchy", &app.view.commands, &semantics, snapshot_operations}));
    write_file(file, take(save_capabilities(manifest)), "capability manifest");
    std::cout << "Inspector capabilities for '" << scenario.name << "' written to " << file << ": "
              << manifest.commands().size() << " commands, " << manifest.targets().size() << " targets, generation "
              << manifest.generation() << ".\n";
}

int capabilities(std::string_view name, const std::string& file) {
    const auto* scenario = find_scenario(name);
    if (!scenario) return 2;
    App app;
    SnapshotRecorder recorder(app, scenario->animation);
    scenario->run(app, recorder);
    write_capabilities(app, *scenario, accepted_semantics(app), file);
    return 0;
}

// What a scenario changed in meaning: the launch state against the scenario's final generation.
void write_semantic_diff(const SnapshotScenario& scenario, const SemanticSnapshot& before,
                         const SemanticSnapshot& after, const std::string& file) {
    const auto diff = take(diff_semantics(before, after));
    write_file(file, take(save_semantic_diff(diff)), "semantic diff");
    std::cout << "Inspector semantic diff for '" << scenario.name << "' written to " << file << ": generation "
              << diff.from_generation() << " -> " << diff.to_generation() << ", " << diff.changes().size()
              << " changes.\n";
    for (const auto& change : diff.changes()) {
        std::cout << "  " << semantic_change_name(change.kind);
        if (change.target && change.target->id) std::cout << " #" << *change.target->id;
        std::cout << '\n';
    }
}

int semantic_diff(std::string_view name, const std::string& file) {
    const auto* scenario = find_scenario(name);
    if (!scenario) return 2;
    App app;
    SnapshotRecorder recorder(app, scenario->animation);
    const auto before = accepted_semantics(app);
    scenario->run(app, recorder);
    write_semantic_diff(*scenario, before, accepted_semantics(app), file);
    return 0;
}

// One run of a scenario for all three exports: the bundle in <directory>/snapshot, the capability manifest in
// <directory>/capabilities.json and the semantic diff in <directory>/semantic-diff.json. Each is byte for byte
// what --snapshot, --capabilities and --semantic-diff write for the scenario, as
// inspector_hierarchy_export_equivalence checks, because capturing semantics changes no application state.
int export_scenario(std::string_view name, const std::string& directory, const reference_fonts::Fonts* fonts) {
    const auto* scenario = find_scenario(name);
    if (!scenario) return 2;
    App app(default_extra_items, nullptr, fonts);
    SnapshotRecorder recorder(app, scenario->animation, fonts);
    const auto before = accepted_semantics(app);
    scenario->run(app, recorder);
    const auto after = accepted_semantics(app);
    const auto root = std::filesystem::path(directory);
    write_capabilities(app, *scenario, after, (root / "capabilities.json").string());
    write_semantic_diff(*scenario, before, after, (root / "semantic-diff.json").string());
    write_bundle(app, *scenario, recorder, (root / "snapshot").string(), fonts);
    return 0;
}

// Fails unless the registered names are exactly the scenario table, so no scenario drops out of CTest.
int snapshot_scenarios_registered(std::span<char* const> names) {
    std::set<std::string_view> registered;
    for (const auto* name : names) {
        require(registered.insert(name).second,
                ("Snapshot scenario '" + std::string(name) + "' is registered twice").c_str());
        require(std::any_of(std::begin(snapshot_scenarios), std::end(snapshot_scenarios),
                            [&](const SnapshotScenario& scenario) { return scenario.name == name; }),
                ("Unknown snapshot scenario '" + std::string(name) + "'").c_str());
    }
    for (const auto& scenario : snapshot_scenarios)
        require(registered.contains(scenario.name),
                ("Snapshot scenario '" + std::string(scenario.name) + "' is not registered").c_str());
    std::cout << "All " << std::size(snapshot_scenarios) << " Inspector snapshot scenarios are registered.\n";
    return 0;
}

#ifdef _WIN32
// Where the window keeps its panel layout unless --layout names a file; empty without a local application data folder.
std::filesystem::path default_layout_path() {
    wchar_t folder[MAX_PATH];
    const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", folder, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return {};
    return std::filesystem::path(folder) / "Kumihimo" / "inspector-layout.json";
}

int native(std::string_view mode, const reference_fonts::Fonts* fonts, const std::filesystem::path& layout_path) {
    const bool smoke = mode != "--native", exchange = mode == "--clipboard-smoke";
    if (exchange) settings_native::require_private_clipboard();
    App app(default_extra_items, nullptr, fonts, settings_native::double_click_time());
    settings_native::Glyphs glyphs;
    GlyphCache cache(fonts ? *fonts->rasterizer : static_cast<GlyphRasterizer&>(glyphs));
    CpuFrameCapture frames(&cache);
    app.prepare_glyphs(cache);
    settings_native::Window window;
    app.clipboard_read = [&] { return settings_native::clipboard::read(window.handle); };
    app.clipboard_write = [&](std::string_view text) { return settings_native::clipboard::write(window.handle, text); };
    app.file_dialog = [&](const ui::FileDialogRequest& request) {
        return inspector_file_dialog::choose(window.handle, request);
    };
    app.file_exists = inspector_file_dialog::exists;
    window.title = L"Kumihimo Hierarchy / Inspector - select an item, edit its properties";
    window.size = app.viewport;
    glyphs.cells = inspector_text::cells;
    // The error notice shows feedback in the window. Feedback uses fixed ASCII phrases, so the title shows it
    // instead while the window cannot, such as after text measurement failed.
    std::wstring shown_title;
    const auto feedback = [&](const std::string&) {
        const auto title =
            app.feedback.empty() || app.feedback_shown()
                ? std::wstring(window.title)
                : L"Kumihimo Hierarchy / Inspector - " + std::wstring(app.feedback.begin(), app.feedback.end());
        if (title == shown_title) return;
        shown_title = title;
        SetWindowTextW(window.handle, title.c_str());
    };
    window.input = [&](InputEvent event, CommandSource source) {
        const auto previous = app.feedback;
        app.input(std::move(event), source);
        // A browse command's chooser opens once dispatch has returned; it is modal to the window.
        app.open_file_dialog();
        feedback(previous);
    };
    window.composition = [&](settings_native::Window::ImeEvent event) {
        using Kind = settings_native::Window::ImeKind;
        const auto previous = app.feedback;
        app.ime({event.kind == Kind::start    ? ImeStep::Kind::start
                 : event.kind == Kind::update ? ImeStep::Kind::update
                 : event.kind == Kind::commit ? ImeStep::Kind::commit
                                              : ImeStep::Kind::cancel,
                 std::move(event.text), event.caret, std::move(event.clauses)});
        feedback(previous);
    };
    window.caret = [&] { return app.caret_rect(); };
    window.candidate_anchor = [&] { return app.candidate_anchor(); };
    // Host time for transitions, in seconds since the window opened. With Windows animations switched off
    // ("Animation effects"), styles resolve without motion; the smoke always exercises it.
    const auto origin = std::chrono::steady_clock::now();
    const auto clock = [origin] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - origin).count();
    };
    window.settings_changed = [&] {
        app.caret_blink = CaretBlink(settings_native::caret_blink());
        BOOL animations = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0) == FALSE) animations = TRUE;
        app.prefer(smoke || animations != FALSE ? Motion::full : Motion::none);
    };
    window.settings_changed();
    double sampled_time = 0;
    window.capture = [&] {
        // Host-run work advances on every frame, whatever the motion preference.
        sampled_time = clock();
        app.advance(sampled_time);
        const auto& paint = app.present(sampled_time);
        return take(frames.capture(
            {app.view.commands.generation(), app.viewport, 1, take(capture_extent(app.viewport, 1)), &paint, 0us}));
    };
    // Even a slow raster pass must get a final settled frame after an intermediate sample.
    window.animating = [&] {
        return app.working() || app.waiting() || app.animating(sampled_time) || app.scrolls_selection();
    };
    window.changes_in = [&]() -> std::optional<double> {
        const auto at = app.caret_changes_at(sampled_time);
        return at ? std::optional(*at - clock()) : std::nullopt;
    };
    // The Performance panel records the window's runtime updates from launch and shows them about every 100 ms
    // while it is shown and live.
    app.profile({.enabled = true});
    window.poll = [&] { return app.refresh_performance(clock()); };
    window.focused = [&]() -> std::optional<Rect> {
        const auto focused = app.view.focused;
        if (!focused || !take(scroll_into_view(app.view.hit(), *focused)).empty()) return {};
        return app.view.box(*app.view.tree->get(*focused)->id).visual_bounds();
    };
    // Text and numeric inputs take committed WM_CHAR text and Return; only the name and notes editors attach the IME.
    window.editing = [&] {
        const auto focused = app.view.focused;
        return app.focused_text(focused) || app.focused_number(focused);
    };
    window.ime_editing = [&] { return app.focused_text(app.view.focused).has_value(); };
    window.resized = [&](Size viewport) { app.resize(viewport); };
    window.resize_cursor = [&](Point point) { return app.horizontal_cursor(point); };
    window.vertical_resize_cursor = [&](Point point) { return app.vertical_cursor(point); };
    window.text_cursor = [&](Point point) { return app.text_cursor(point); };
    // Notes exchange text with another process through the Windows clipboard.
    const auto exchange_notes = [&](settings_native::Window& host) {
        const auto notes = [&]() -> const TextEditState& { return app.state.item().notes; };
        app.focus_id("notes");
        host.control('A');
        host.control('V');
        require(!notes().text.empty() && notes().text.find('\r') == std::string::npos &&
                    notes().text.find('\n') != std::string::npos && app.feedback.empty(),
                "Notes must take the lines another process copied");
        host.message(WM_CHAR, '!');
        const auto text = notes().text;
        host.control('A');
        host.control('C');
        require(notes().text == text && take(settings_native::clipboard::read(host.handle)).size() > text.size(),
                "Copy must keep the notes and write CRLF line breaks");
        host.control('X');
        require(notes().text.empty() && app.feedback.empty(), "Cut must empty the notes once they are copied");
    };
    auto verify = [&](settings_native::Window& host) {
        // Exercise key mapping without changing the user's live OS clipboard.
        std::string clipboard;
        app.clipboard_read = [&]() -> Result<std::string> { return {clipboard, {}}; };
        app.clipboard_write = [&](std::string_view text) {
            clipboard = text;
            return std::vector<Diagnostic>{};
        };
        const auto control_key = [&](WPARAM key, LPARAM flags = 1) { host.control(key, flags); };
        const std::wstring unicode{L'\x65e5', L'\x672c', L'\xd83d', L'\xde00'};
        const char* japanese = "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e"; // Japanese kanji
        kumihimo::GlyphRasterRequest wide{{0}, 0x65e5, 16 * 64}, narrow{{0}, 'N', 16 * 64};
        require(take(glyphs.rasterize(wide)).width == 2 * take(glyphs.rasterize(narrow)).width,
                "Native glyphs must give wide Japanese scalars two cells");
        const std::string utf8 = "\xe6\x97\xa5\xe6\x9c\xac\xf0\x9f\x98\x80";
        require(take(settings_native::clipboard::decode(unicode)) == utf8 &&
                    take(settings_native::clipboard::encode(utf8)) == unicode &&
                    !settings_native::clipboard::decode(std::wstring{L'\xd800'}) &&
                    !settings_native::clipboard::encode(std::string("\xc0\xaf", 2)) &&
                    !settings_native::clipboard::decode(std::wstring(1400, L'\x65e5')) &&
                    !settings_native::clipboard::encode(std::string("a\0b", 3)),
                "Native clipboard conversion must preserve Unicode and reject invalid or oversized values");
        auto click = [&](const char* id) {
            const auto point = host.physical(app.view.reachable(id));
            host.message(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(point.x, point.y));
            host.message(WM_LBUTTONUP, 0, MAKELPARAM(point.x, point.y));
        };
        // Hovering a row starts its fade on the next presentation; the frame timer keeps presenting until it
        // settles, then stops.
        {
            const auto row = host.physical(app.view.center("hierarchy-item-sphere"));
            const auto before = host.presentations;
            host.message(WM_MOUSEMOVE, 0, MAKELPARAM(row.x, row.y));
            require(app.animating(clock()), "A native hover must start a running transition");
            const auto pump = [&](auto until) {
                while (!until()) {
                    MSG queued{};
                    while (PeekMessageW(&queued, nullptr, 0, 0, PM_REMOVE)) {
                        TranslateMessage(&queued);
                        DispatchMessageW(&queued);
                    }
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
                }
            };
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            pump([&] { return !app.animating(clock()) || std::chrono::steady_clock::now() >= deadline; });
            // One more ordinary paint after settling presents the accepted frame exactly. A CPU frame of this
            // window can take about as long as the 0.16-second fade, so a slow machine may present only one
            // frame during it.
            InvalidateRect(host.handle, nullptr, FALSE);
            UpdateWindow(host.handle);
            require(!app.animating(clock()) && host.presentations >= before + 2,
                    "Native frame requests must present the fade and stop once it settles");
            // Once settled, the frame timer stops: idle messages present nothing more.
            const auto settled = host.presentations;
            const auto idle = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
            pump([&] { return std::chrono::steady_clock::now() >= idle; });
            require(host.presentations == settled, "The frame timer must stop once the fade settles");
            const auto away = host.physical(app.view.center("actions"));
            host.message(WM_MOUSEMOVE, 0, MAKELPARAM(away.x, away.y));
        }
        // A focused caret blinks on one timer per change, then rests shown without further presentations.
        {
            const auto focused = app.focused_id();
            app.caret_blink = CaretBlink({.interval = .2, .timeout = .6});
            app.focus_id("name");
            int changes = 0;
            bool shown = true;
            const auto pump = [&](double seconds, auto until) {
                const auto deadline = clock() + seconds;
                while (!until() && clock() < deadline) {
                    MSG queued{};
                    while (PeekMessageW(&queued, nullptr, 0, 0, PM_REMOVE)) {
                        TranslateMessage(&queued);
                        DispatchMessageW(&queued);
                        if (const bool now = app.caret_blink.visible(sampled_time); now != shown) {
                            shown = now;
                            ++changes;
                        }
                    }
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
                }
            };
            InvalidateRect(host.handle, nullptr, FALSE);
            UpdateWindow(host.handle);
            pump(5, [&] { return !app.caret_changes_at(sampled_time) && !app.animating(sampled_time); });
            require(changes >= 2 && shown && !app.caret_changes_at(sampled_time),
                    "A native caret must blink by itself and then stay shown");
            const auto settled = host.presentations;
            pump(.5, [] { return false; });
            require(host.presentations == settled, "A resting caret must present nothing more");
            app.caret_blink = CaretBlink(settings_native::caret_blink());
            if (focused) app.focus_id(*focused);
        }
        // An item check advances on the frame timer from its first presentation until it finishes, then the
        // timer stops; its progress publishes ordinary views in between.
        {
            require(app.invoke("check.start").status == CommandOutcomeStatus::success, "Native Check items must run");
            const auto before = host.presentations;
            const auto generation = app.view.commands.generation();
            InvalidateRect(host.handle, nullptr, FALSE);
            UpdateWindow(host.handle);
            require(app.working(), "A native item check must keep working after its first frame");
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (app.working() && std::chrono::steady_clock::now() < deadline) {
                MSG queued{};
                while (PeekMessageW(&queued, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&queued);
                    DispatchMessageW(&queued);
                }
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
            }
            // A late frame checks every item due by then, so only progress in several views is required.
            require(!app.working() && app.view.tree->find("check-result") && host.presentations >= before + 3 &&
                        app.view.commands.generation() >= generation + 3,
                    "Native frames must advance the item check through progress views to its results");
            require(app.invoke("check.close").status == CommandOutcomeStatus::success,
                    "Native check results must close");
        }
        // Wheel a scroll view back to its top without moving focus.
        auto wheel_top = [&](const char* id) {
            const auto center = host.physical(app.view.center(id));
            POINT screen{center.x, center.y};
            require(ClientToScreen(host.handle, &screen) != FALSE, "Cannot map native wheel position");
            host.message(WM_MOUSEWHEEL, MAKEWPARAM(0, 20 * WHEEL_DELTA), MAKELPARAM(screen.x, screen.y));
            require(app.view.box(id).scroll->offset.y == 0, "Native wheel must reach the top of the scroll view");
        };
        auto seek = [&](const char* id, bool backward = false) {
            for (int i = 0; i < 32; ++i) {
                if (app.view.focused == app.view.tree->find(id)) return;
                if (backward) {
                    BYTE original[256]{}, modified[256]{};
                    require(GetKeyboardState(original) != FALSE, "Cannot read smoke keyboard state");
                    std::copy(std::begin(original), std::end(original), std::begin(modified));
                    modified[VK_SHIFT] = 0x80;
                    require(SetKeyboardState(modified) != FALSE, "Cannot inject smoke Shift key");
                    try {
                        host.message(WM_KEYDOWN, VK_TAB, 1);
                    } catch (...) {
                        SetKeyboardState(original);
                        throw;
                    }
                    require(SetKeyboardState(original) != FALSE, "Cannot restore smoke keyboard state");
                } else {
                    host.message(WM_KEYDOWN, VK_TAB, 1);
                }
            }
            throw std::runtime_error("Native Tab cannot reach " + std::string(id));
        };
        const auto caption = [&] {
            wchar_t title[256]{};
            require(GetWindowTextW(host.handle, title, 256) > 0, "Cannot read Inspector feedback");
            return std::wstring(title);
        };
        // Feedback shows in the error notice, or in the title while the window cannot present the notice.
        const auto shows_feedback = [&](std::string_view text) {
            if (app.feedback.find(text) == std::string::npos) return false;
            if (app.feedback_shown()) return caption() == window.title;
            return caption().find(std::wstring(text.begin(), text.end())) != std::wstring::npos;
        };
        require(host.presentations > 0, "Inspector window must present");
        click("hierarchy-item-cube");
        host.message(WM_KEYDOWN, VK_DOWN, 1);
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        require(app.state.selected == "sphere", "Native arrow/Activate must select the next hierarchy item");
        host.message(WM_KEYDOWN, VK_UP, 1);
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        require(app.state.selected == "cube", "Native hierarchy navigation must return to the previous item");
        seek("name");
        host.message(WM_KEYDOWN, VK_END, 1);
        const auto before_edit_rejection = app.state.item().name;
        const auto edit_generation = app.view.commands.generation();
        app.text.reject = true;
        host.message(WM_CHAR, '?');
        require(app.state.item().name == before_edit_rejection && app.view.commands.generation() == edit_generation &&
                    caption().find(L"Name edit could not finish.") != std::wstring::npos && window.editing(),
                "Rejected native typing must retain the editor and show feedback without closing");
        app.text.reject = false;
        host.message(WM_CHAR, '!');
        require(app.edit_diagnostics.empty() && caption() == window.title,
                "Successful native typing must clear rejection feedback");
        control_key('A');
        const auto before_copy = app.state.item().name;
        control_key('C');
        host.message(WM_CHAR, 3);
        require(clipboard == "Cube!" && app.state.item().name == before_copy,
                "Native Control+C must copy the selection without inserting its WM_CHAR");
        const auto before_paste = app.executions;
        clipboard = utf8;
        control_key('V');
        host.message(WM_CHAR, 22);
        control_key('V', 1 | (LPARAM{1} << 30));
        require(app.state.item().name.text == utf8 && app.executions == before_paste + 1,
                "Native Control+V must replace once and ignore character/repeat messages");
        control_key('A');
        const auto before_cut = app.state.item().name;
        const auto cut_executions = app.executions;
        control_key('X');
        host.message(WM_CHAR, 24);
        control_key('X', 1 | (LPARAM{1} << 30));
        require(clipboard == utf8 && app.state.item().name.text.empty() &&
                    app.state.item().name.revision == before_cut.revision + 1 && app.state.item().name.anchor == 0 &&
                    app.state.item().name.caret == 0 && app.executions == cut_executions + 1,
                "Native Control+X must cut Unicode once and suppress character/repeat messages");
        control_key('V');
        require(app.state.item().name.text == utf8, "Native paste must restore the cut Unicode text");
        clipboard = "bad\ntext";
        const auto before_rejection = app.state.item().name;
        control_key('V');
        require(app.state.item().name == before_rejection && !app.clipboard_diagnostics.empty() &&
                    shows_feedback("Use a single line") && app.feedback_shown(),
                "Rejected native paste must leave the application usable and show an error notice");
        control_key('A');
        clipboard = std::string(4096, 'n');
        control_key('V');
        require(app.state.item().name.text == clipboard && app.clipboard_diagnostics.empty() && !app.feedback_shown(),
                "A name far wider than its field must be presented: glyphs clipped away need no atlas");
        control_key('A');
        const auto wide_name = app.state.item().name;
        // A full UTF-8 buffer whose scalar count fits the native frame's atlas budget.
        std::string full_unicode;
        for (int i = 0; i < 1024; ++i) full_unicode += "\xf0\x9f\x98\x80";
        require(app.try_edit({wide_name.owner, wide_name.revision, TextEditInsert{full_unicode}}).status ==
                    CommandOutcomeStatus::success,
                "Native rejection fixture must fill the name buffer");
        const auto full_name = app.state.item().name;
        const auto full_executions = app.executions;
        host.message(WM_CHAR, '!');
        require(app.state.item().name == full_name && app.executions == full_executions &&
                    shows_feedback("4096 UTF-8 bytes") && window.editing(),
                "Typing beyond the name limit must show feedback and retain accepted text");
        host.message(WM_KEYDOWN, VK_BACK, 1);
        require(app.state.item().name.text.size() == 4092 && app.edit_diagnostics.empty() && caption() == window.title,
                "Backspace after a rejected native edit must recover and clear feedback");
        control_key('A');
        clipboard = "Cube!";
        control_key('V');
        // Injected IME session: the window reads strings from these services instead of an IME.
        std::wstring composition_string, result_string;
        LONG cursor = 0;
        std::vector<DWORD> notifications;
        host.ime_string = [&](DWORD kind) -> std::optional<std::wstring> {
            return kind == GCS_RESULTSTR ? result_string : composition_string;
        };
        host.ime_cursor = [&] { return cursor; };
        host.ime_notify = [&](DWORD action) { notifications.push_back(action); };
        control_key('A');
        host.message(WM_CHAR, 'N');
        require(host.ime_attached() && !host.composing(), "The focused name editor must attach the IME");
        host.message(WM_IME_STARTCOMPOSITION);
        composition_string = L"\x306b\x307b\x3093\x3054"; // nihongo preedit
        cursor = 4;
        host.message(WM_IME_COMPOSITION, 0, GCS_COMPSTR | GCS_CURSORPOS);
        require(host.composing() && app.state.item().name.text == "N" &&
                    app.state.item().name.composition->preedit == "\xe3\x81\xab\xe3\x81\xbb\xe3\x82\x93\xe3\x81\x94" &&
                    app.state.item().name.composition->caret == 12,
                "Native composition must deliver UTF-8 preedit and caret without committing");
        const auto preedit_caret = *app.caret_rect();
        const auto placed = host.physical(preedit_caret.origin);
        require(host.ime_area && host.ime_area->left == placed.x && host.ime_area->top == placed.y,
                "Native candidate placement must use the logical preedit caret");
        // Converted into two clauses with the second as the target, as GCS_COMPCLAUSE and GCS_COMPATTR report them.
        std::vector<DWORD> clause_offsets{0, 2, 4};
        std::vector<BYTE> attributes{ATTR_CONVERTED, ATTR_CONVERTED, ATTR_TARGET_CONVERTED, ATTR_TARGET_CONVERTED};
        host.ime_bytes = [&](DWORD kind) {
            if (kind == GCS_COMPATTR) return attributes;
            const auto* bytes = reinterpret_cast<const BYTE*>(clause_offsets.data());
            return std::vector<BYTE>(bytes, bytes + clause_offsets.size() * sizeof(DWORD));
        };
        host.message(WM_IME_COMPOSITION, 0, GCS_COMPSTR | GCS_CURSORPOS | GCS_COMPCLAUSE | GCS_COMPATTR);
        const auto& underlines = app.view.editing.front().selection;
        require(app.state.item().name.composition->clauses ==
                        std::vector<PreeditClause>{{0, 6, false}, {6, 12, true}} &&
                    underlines.size() == 2 && underlines[0].size.height == 1 && underlines[1].size.height == 2,
                "Native clauses must reach the editor and underline the target more strongly");
        const auto beside_target = [&] {
            const auto at = host.physical(app.candidate_anchor()->origin);
            return host.ime_area->left == at.x && host.ime_area->top == at.y;
        };
        require(beside_target() && host.ime_area->left < host.ime_caret->left,
                "The candidate window must open beside the clause being converted");
        // Scrolling moves the editor; the next paint moves the candidate window with it.
        const auto unscrolled = *host.ime_area;
        const auto over = host.physical(app.view.center("inspector"));
        POINT screen{over.x, over.y};
        require(ClientToScreen(host.handle, &screen) != FALSE, "Cannot map native wheel position");
        const int notch = app.view.box("inspector").scroll->offset.y > 0 ? WHEEL_DELTA : -WHEEL_DELTA;
        for (const int turn : {notch, -notch}) {
            host.message(WM_MOUSEWHEEL, MAKEWPARAM(0, turn), MAKELPARAM(screen.x, screen.y));
            RedrawWindow(host.handle, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            require(host.composing() && beside_target() && (host.ime_area->top != unscrolled.top) == (turn == notch),
                    "The candidate window must follow the scrolled editor");
        }
        clause_offsets = {0, 3}; // Not the whole preedit.
        host.message(WM_IME_COMPOSITION, 0, GCS_COMPSTR | GCS_CURSORPOS | GCS_COMPCLAUSE | GCS_COMPATTR);
        require(app.state.item().name.composition->clauses.empty(), "Clauses that do not fit must be left out");
        host.ime_bytes = {};
        const auto during = app.state.item().name;
        host.message(WM_KEYDOWN, VK_TAB, 1);
        host.message(WM_CHAR, 'z');
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        require(app.state.item().name == during && window.editing(),
                "Keys and characters during composition must stay with the IME");
        result_string = L"\x65e5\x672c\x8a9e"; // Japanese kanji
        host.message(WM_IME_COMPOSITION, 0, GCS_RESULTSTR);
        host.message(WM_IME_ENDCOMPOSITION);
        require(!host.composing() && !app.composing() && app.state.item().name.text == "N" + std::string(japanese),
                "Native result must commit once and end the session");
        host.message(WM_IME_STARTCOMPOSITION);
        composition_string = L"\xd83d\xde00\x3042"; // Emoji and hiragana, with a cursor inside the surrogate pair.
        cursor = 1;
        host.message(WM_IME_COMPOSITION, 0, GCS_COMPSTR | GCS_CURSORPOS);
        require(app.state.item().name.composition->caret == 0, "Native caret must not split a surrogate pair");
        host.message(WM_IME_ENDCOMPOSITION);
        require(!app.composing() && app.state.item().name.text == "N" + std::string(japanese),
                "Ending without a result must cancel preedit");
        host.message(WM_IME_STARTCOMPOSITION);
        result_string = std::wstring{L'\xd800'};
        host.message(WM_IME_COMPOSITION, 0, GCS_RESULTSTR);
        host.message(WM_IME_ENDCOMPOSITION);
        require(!app.composing() && app.state.item().name.text == "N" + std::string(japanese),
                "Malformed native result must cancel instead of committing");
        host.message(WM_IME_STARTCOMPOSITION);
        composition_string = L"\x3042";
        cursor = 1;
        host.message(WM_IME_COMPOSITION, 0, GCS_COMPSTR | GCS_CURSORPOS);
        host.message(WM_KILLFOCUS);
        require(!host.composing() && !app.composing() && notifications.back() == CPS_CANCEL &&
                    app.state.item().name.text == "N" + std::string(japanese),
                "Window focus loss must cancel the platform session and preedit");
        // A pointer press first completes the platform session, as a real IME would synchronously.
        host.ime_notify = [&](DWORD action) {
            notifications.push_back(action);
            if (action != CPS_COMPLETE) return;
            result_string = L"\x3042";
            host.message(WM_IME_COMPOSITION, 0, GCS_RESULTSTR);
            host.message(WM_IME_ENDCOMPOSITION);
        };
        host.message(WM_IME_STARTCOMPOSITION);
        host.message(WM_IME_COMPOSITION, 0, GCS_COMPSTR | GCS_CURSORPOS);
        // The taller Inspector card may be scrolled; the wheel neither moves focus nor ends the session.
        wheel_top("inspector");
        require(host.composing(), "Native wheel must keep the composition session");
        // The visible selected-item button takes press focus without changing selection.
        click("selected");
        require(notifications.back() == CPS_COMPLETE && app.state.selected == "cube" &&
                    app.state.item().name.text == "N" + std::string(japanese) + "\xe3\x81\x82" && !app.composing() &&
                    !host.composing() && !window.editing() && !host.ime_attached(),
                "A press must commit the completed result before moving focus and detaching the IME");
        seek("name");
        require(host.ime_attached(), "Returning to the name editor must reattach the IME");
        require(window.text_cursor(app.view.reachable("name-value")) &&
                    !window.resize_cursor(app.view.reachable("name")),
                "Native text fields must request the I-beam cursor");
        host.ime_string = {};
        host.ime_cursor = {};
        host.ime_notify = {};
        control_key('A');
        clipboard = "Cube!";
        control_key('V');
        seek("enabled");
        host.message(WM_KEYDOWN, VK_SPACE, 1);
        seek("amount");
        host.message(WM_KEYDOWN, VK_RIGHT, 1);
        seek("scale");
        require(window.editing() && !host.ime_attached(), "Scale must take text without attaching the IME");
        control_key('A');
        for (const auto unit : {L'2', L'.', L'5'}) host.message(WM_CHAR, unit);
        require(app.state.item().scale == 1 && app.state.item().scale_draft.text == "2.5",
                "Native characters must edit only the Scale draft");
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        host.message(WM_KEYDOWN, VK_UP, 1);
        require(app.state.item().scale == 2.6, "Native Return must apply and Up must step Scale");
        host.message(WM_CHAR, L'x');
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        require(app.state.item().scale == 2.6 && shows_feedback("Scale could not finish.") && app.feedback_shown(),
                "A native invalid Scale draft must be rejected with an error notice");
        host.message(WM_KEYDOWN, VK_ESCAPE, 1);
        require(app.state.item().scale_draft.text == "2.6" && caption() == window.title,
                "Native Escape must revert the Scale draft and clear feedback");
        // Reset reports its result in a notice whose Undo restores the edit.
        click("tool-reset");
        require(app.state.item().scale == 1 && app.view.tree->find("notices-result"),
                "Native Reset must show a result notice");
        click("notices-result-action");
        require(app.state.item().scale == 2.6 && app.state.notices.empty(),
                "Native Undo in the notice must restore the edit and remove the notice");
        seek("scale");
        click("scale-decrease");
        require(app.state.item().scale == 2.5, "A native step-part press must step Scale");
        seek("position-y");
        control_key('A');
        for (const auto unit : {L'-', L'3'}) host.message(WM_CHAR, unit);
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        host.message(WM_KEYDOWN, VK_DOWN, 1);
        require(app.state.item().position == std::array<double, 3>{0, -3.1, 0} && app.state.item().scale == 2.5,
                "Native characters, Return and Down must edit only the focused Position component");
        // Dragging the X label scrubs only that component under OS capture, with the resize cursor.
        const auto x_label = app.view.reachable("position-x-label");
        const auto grab = host.physical(x_label);
        const auto scrubbed = host.physical({x_label.x + 12, x_label.y});
        require(window.resize_cursor(x_label) && !window.text_cursor(x_label),
                "Native scrubbable fields must request the horizontal cursor");
        host.message(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(grab.x, grab.y));
        require(GetCapture() == host.handle && app.focused_on("position-x"), "A native scrub press must capture");
        host.message(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(scrubbed.x, scrubbed.y));
        host.message(WM_LBUTTONUP, 0, MAKELPARAM(scrubbed.x, scrubbed.y));
        require(app.state.item().position == std::array<double, 3>{.3, -3.1, 0} && app.state.item().scale == 2.5 &&
                    app.observed_value("position-x") == "0.3",
                "A native drag must scrub only the Position component under the pointer");
        // Notes take committed characters, Return as a line break and Up by row, with the IME attached.
        seek("notes");
        require(window.editing() && host.ime_attached(), "Native Notes must accept text and attach the IME");
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        for (const auto unit : {L'O', L'K'}) host.message(WM_CHAR, unit);
        host.message(WM_KEYDOWN, VK_UP, 1);
        require(app.state.item().notes.text == "Unit cube for layout checks.\nKeep it at the origin.\nOK" &&
                    app.state.item().notes.caret == 31 && app.state.item().position[1] == -3.1,
                "Native Return, characters and Up must edit only the notes, by row");
        // Shift+Tab back from Notes and Position reaches the tabs instead of wrapping the Hierarchy.
        seek("sections-tab-general", true);
        host.message(WM_KEYDOWN, VK_RIGHT, 1);
        require(app.state.section == "display" && app.view.tree->find("visibility"),
                "Native Right must select the Display tab");
        seek("visibility-option-inherited");
        host.message(WM_KEYDOWN, VK_DOWN, 1);
        require(app.state.item().visibility == "visible", "Native arrows must select the next Visibility option");
        host.message(WM_KEYDOWN, VK_DOWN, 1);
        seek("shadows");
        host.message(WM_KEYDOWN, VK_SPACE, 1);
        seek("purpose");
        host.message(WM_KEYDOWN, VK_SPACE, 1);
        require(app.state.menu == OpenMenu::purpose && app.focused_on("purpose-option-default"),
                "Native Space must open the Purpose list at its selection");
        host.message(WM_KEYDOWN, VK_DOWN, 1);
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        require(app.state.item().purpose == "render" && app.state.menu == OpenMenu::none && app.focused_on("purpose"),
                "Native arrows and Return must choose a Purpose");
        seek("display-color");
        host.message(WM_KEYDOWN, VK_SPACE, 1);
        require(app.state.menu == OpenMenu::color && app.focused_on("display-color-area"),
                "Native Space must open the Display color panel at its area");
        host.message(WM_KEYDOWN, VK_RIGHT, 1);
        host.message(WM_KEYDOWN, VK_UP, 1);
        host.message(WM_KEYDOWN, VK_TAB, 1);
        host.message(WM_KEYDOWN, VK_RIGHT, 1);
        require(app.focused_on("display-color-hue") && app.state.menu == OpenMenu::color,
                "Native Tab must move within the open Display color panel");
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        require(app.state.item().color == HsvColor{5, 0.05, 0.55} && app.state.menu == OpenMenu::none &&
                    app.focused_on("display-color"),
                "Native arrows and Return must adjust the Display color and close its panel");
        seek("material");
        require(window.editing() && host.ime_attached(), "Native Material must accept text and attach the IME");
        for (const auto unit : {L'g', L'l'}) host.message(WM_CHAR, unit);
        require(app.state.menu == OpenMenu::material && app.state.material_active == "glass",
                "Native characters must open the Material list at the first match");
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        require(app.state.item().material == "glass" && app.state.menu == OpenMenu::none &&
                    app.focused_on("material") && app.observed_value("material") == "Glass",
                "Native Return must choose the matching Material");
        const auto cube = app.state.item();
        require(cube.name.text == "Cube!" && !cube.enabled && cube.amount == 55 && cube.visibility == "hidden" &&
                    !cube.shadows && cube.purpose == "render" && cube.color == HsvColor{5, 0.05, 0.55} &&
                    cube.material == "glass",
                "Native fields must accept edits");
        // Tab traversal revealed the last Hierarchy row and the Visibility choices; wheel both back.
        wheel_top("hierarchy");
        wheel_top("inspector");
        require(app.state.item() == cube,
                "Native wheel must reveal the first Hierarchy rows without changing selection");
        click("hierarchy-item-sphere");
        require(app.state.selected == "sphere" && app.state.item().name.text == "Sphere",
                "Native pointer press/release must select another hierarchy item");
        click("hierarchy-item-cube");
        require(app.state.item() == cube, "Native select/edit/return must preserve per-item state");
        // Dragging the Light row below Camera reorders the Hierarchy under OS capture.
        const auto light = host.physical(app.view.reachable("hierarchy-item-light"));
        const auto camera = app.view.box("hierarchy-item-camera").border_box;
        const auto below =
            host.physical({camera.origin.x + camera.size.width / 2, camera.origin.y + camera.size.height * .8f});
        host.message(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(light.x, light.y));
        host.message(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(below.x, below.y));
        require(GetCapture() == host.handle && app.reordering() && drop_target(app) &&
                    drop_target(app)->key == "camera",
                "A native row drag must capture and mark the insertion point");
        host.message(WM_LBUTTONUP, 0, MAKELPARAM(below.x, below.y));
        require(app.state.items[3].id == "camera" && app.state.items[4].id == "light" && app.state.selected == "cube" &&
                    app.state.item() == cube,
                "A native drop must reorder the Hierarchy without changing selection");
        const auto selected = host.physical(app.view.center("selected"));
        host.message(WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(selected.x, selected.y));
        host.message(WM_RBUTTONUP, 0, MAKELPARAM(selected.x, selected.y));
        require(app.state.menu == OpenMenu::context, "Native right-click must open selected-item actions");
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        require(window.editing() && app.state.menu == OpenMenu::none && app.state.section == "general",
                "Native context Rename must show General and focus the name editor");
        // Windows sends F10 as a system key; it enters the menu bar from the name editor.
        host.message(WM_SYSKEYDOWN, VK_F10, 1);
        require(app.focused_on("menubar-edit") && !window.editing(), "Native F10 must focus the menu bar");
        host.message(WM_KEYDOWN, VK_RIGHT, 1);
        host.message(WM_KEYDOWN, VK_DOWN, 1);
        require(app.state.menu == OpenMenu::bar && app.state.bar_menu == "item" &&
                    app.focused_on("menubar-item-menu-item-item.rename"),
                "Native Right and Down must open the Item menu at its first command");
        host.message(WM_KEYDOWN, VK_ESCAPE, 1);
        host.message(WM_KEYDOWN, VK_ESCAPE, 1);
        require(app.state.menu == OpenMenu::none && window.editing() && app.focused_on("name"),
                "Native Escape must close the menu, then return to the name editor");
        const auto handle = host.physical(app.view.center("dock-split-main-handle"));
        host.message(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(handle.x, handle.y));
        require(GetCapture() == host.handle && app.resizing(), "Native splitter must capture");
        host.message(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(handle.x + 32, handle.y));
        host.message(WM_LBUTTONUP, 0, MAKELPARAM(handle.x + 32, handle.y));
        require(SetWindowPos(host.handle, nullptr, 0, 0, 720, 340, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
                "Native Inspector resize failed");
        require(app.state.item() == cube && app.observed_name("hierarchy-item-cube") == "Cube!" &&
                    host.presentations > 5,
                "Native resize and presentation must preserve accepted edits");
        // Dragging the Inspector tab near the bottom of the Hierarchy docks it there under OS capture.
        {
            const auto left = app.view.box("dock-stack-left").border_box;
            const auto tab = host.physical(app.view.center("dock-stack-right-tab-inspector"));
            const auto below =
                host.physical({left.origin.x + left.size.width / 2, left.origin.y + left.size.height - 12});
            host.message(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(tab.x, tab.y));
            host.message(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(below.x, below.y));
            require(GetCapture() == host.handle && app.docking() && dock_drop(app).has_value(),
                    "Native tab drag must capture and preview the drop");
            host.message(WM_LBUTTONUP, 0, MAKELPARAM(below.x, below.y));
            require(!app.docking() && app.state.dock.root.axis == DockAxis::vertical && app.state.item() == cube,
                    "A native tab drop must dock the Inspector below the Hierarchy");
            const auto split = app.view.center("dock-split-split-1-handle");
            require(window.vertical_resize_cursor(split) && !window.resize_cursor(split),
                    "Native top/bottom handles must request the vertical cursor");
            require(app.invoke("dock.reset").status == CommandOutcomeStatus::success &&
                        app.state.dock == default_dock(),
                    "Reset panel layout must restore the native workspace");
        }
        seek("actions");
        host.message(WM_KEYDOWN, VK_RIGHT, 1);
        host.message(WM_KEYDOWN, VK_RIGHT, 1);
        require(app.focused_on("tool-reset") && app.state.item() == cube,
                "Native arrows must move within the toolbar without running commands");
        host.message(WM_KEYDOWN, VK_SPACE, 1);
        const auto reset = app.state.item();
        require(reset.name == cube.name && reset.enabled && reset.amount == 50 && reset.scale == 1 &&
                    reset.visibility == "inherited" && reset.shadows && reset.purpose == "default" &&
                    reset.color == default_color,
                "Native toolbar Reset must restore the properties and keep the name");
        // Right reaches the now-enabled Undo; Control+Y and Control+Z traverse the same history.
        host.message(WM_KEYDOWN, VK_RIGHT, 1);
        require(app.focused_on("tool-undo"), "Native Right must reach the enabled Undo button");
        host.message(WM_KEYDOWN, VK_SPACE, 1);
        require(app.state.item().enabled == cube.enabled && app.state.item().amount == cube.amount &&
                    app.state.item().position == cube.position && app.state.item().purpose == cube.purpose &&
                    app.state.item().color == cube.color && app.state.history.can_redo(),
                "Native toolbar Undo must restore the reset properties");
        control_key('Y');
        require(app.state.item().amount == 50 && app.state.item().purpose == "default",
                "Native Control+Y must redo Reset");
        control_key('Z');
        require(app.state.item().amount == cube.amount && app.state.item().purpose == cube.purpose,
                "Native Control+Z must undo Reset again");
        // Control+F reaches the Hierarchy search box; typed characters filter the rows and Escape clears them.
        control_key('F');
        require(app.focused_on("search") && window.editing(), "Native Control+F must focus the editing search box");
        for (const auto character : {'L', 'i', 'g'}) host.message(WM_CHAR, character);
        require(app.state.search.text == "Lig" && app.view.tree->find("hierarchy-item-light") &&
                    !app.view.tree->find("hierarchy-item-cube"),
                "Native typing must filter the Hierarchy");
        host.message(WM_KEYDOWN, VK_ESCAPE, 1);
        require(app.state.search.text.empty() && app.view.tree->find("hierarchy-item-cube") && app.focused_on("search"),
                "Native Escape must clear the search");
        // F1 opens the command palette; typed characters filter it, Down moves the active row and Return runs
        // it, returning focus to the search box. Escape closes a reopened palette without a command.
        const bool editing_help = app.state.help_open.contains("editing");
        host.message(WM_KEYDOWN, VK_F1, 1);
        require(app.state.palette && app.focused_on("palette-search") && window.editing(),
                "Native F1 must open the command palette with its editing search box focused");
        for (const auto character : {'h', 'e', 'l', 'p'}) host.message(WM_CHAR, character);
        host.message(WM_KEYDOWN, VK_DOWN, 1);
        host.message(WM_KEYDOWN, VK_RETURN, 1);
        require(!app.state.palette && app.state.help_open.contains("editing") != editing_help &&
                    app.focused_on("search"),
                "Native Return must run the active palette command and restore focus");
        host.message(WM_KEYDOWN, VK_F1, 1);
        host.message(WM_KEYDOWN, VK_ESCAPE, 1);
        require(!app.state.palette && app.focused_on("search"), "Native Escape must close the command palette");
        std::cout << "Inspector native injected-message smoke passed: " << host.presentations << " presentations.\n";
    };
    if (exchange) return window.run(exchange_notes);
    if (smoke) return window.run(verify);
    if (layout_path.empty()) return window.run();
    LayoutFile layout(layout_path);
    app.restore_layout(layout);
    const auto opened = app.state.dock;
    const auto status = window.run();
    // An unchanged arrangement leaves the file alone, also one that could not be used.
    if (app.state.dock != opened)
        for (const auto& diagnostic : layout.save(app.state.dock)) std::cerr << diagnostic.message << '\n';
    return status;
}
#endif
} // namespace

int main(int argc, char** argv) {
    try {
        // A trailing --fonts <backend> of the runs that draw text; the rest of the arguments read as without it.
        std::optional<reference_fonts::Fonts> pinned;
        if (argc >= 4 && std::string_view(argv[argc - 2]) == "--fonts") {
            const std::string_view command(argv[1]);
            require(command == "--snapshot" || command == "--export" || command == "--invoke" ||
                        command == "--native" || command == "--benchmark",
                    snapshot_usage().c_str());
            pinned = reference_fonts::load(argv[argc - 1]);
            argc -= 2;
        }
        const auto* fonts = pinned ? &*pinned : nullptr;
        if (argc == 1) {
            smoke();
            return 0;
        }
        if (std::string_view(argv[1]) == "--benchmark")
            return run_benchmark({argv + 2, static_cast<std::size_t>(argc - 2)}, fonts);
        if (argc == 4 && std::string_view(argv[1]) == "--snapshot") return snapshot(argv[2], argv[3], fonts);
        if (argc == 5 && std::string_view(argv[1]) == "--snapshot" && std::string_view(argv[4]) == "--explain-layout")
            return snapshot(argv[2], argv[3], fonts, true);
        if (argc == 4 && std::string_view(argv[1]) == "--capabilities") return capabilities(argv[2], argv[3]);
        if (argc == 4 && std::string_view(argv[1]) == "--semantic-diff") return semantic_diff(argv[2], argv[3]);
        if (argc == 4 && std::string_view(argv[1]) == "--export") return export_scenario(argv[2], argv[3], fonts);
        if (argc == 5 && std::string_view(argv[1]) == "--invoke") return invoke(argv[2], argv[3], argv[4], fonts);
        if (argc == 3 && std::string_view(argv[1]) == "--smoke") return smoke_case(argv[2]);
        if (argc >= 3 && std::string_view(argv[1]) == "--smoke-cases")
            return smoke_cases_registered({argv + 2, static_cast<std::size_t>(argc - 2)});
        if (argc >= 3 && std::string_view(argv[1]) == "--snapshot-scenarios")
            return snapshot_scenarios_registered({argv + 2, static_cast<std::size_t>(argc - 2)});
        const bool laid_out =
            argc == 4 && std::string_view(argv[1]) == "--native" && std::string_view(argv[2]) == "--layout";
        const std::string_view mode = argc == 2 || laid_out ? argv[1] : "";
        require(mode == "--native" || mode == "--native-smoke" || mode == "--clipboard-smoke",
                snapshot_usage().c_str());
#ifdef _WIN32
        return native(argv[1], fonts, laid_out ? std::filesystem::path(argv[3]) : default_layout_path());
#else
        throw std::runtime_error("The Inspector native host currently requires Windows");
#endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
#endif // KUMIHIMO_EXAMPLE_LIBRARY
