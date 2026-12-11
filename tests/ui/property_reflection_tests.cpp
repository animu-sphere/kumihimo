#include <kumihimo/ui/property_reflection.hpp>
#include "../check.hpp"
#include <algorithm>
#include <iostream>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {

template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics) message += error.code + " at " + error.path + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}

constexpr HsvColor gray{0, 0, 0.5};
const std::vector<PropertySection> sections{{"general", "General"}, {"display", "Display"}};

// One property of every editor, across two sections.
std::vector<ReflectedProperty> declared() {
    return {
        {.id = "name", .caption = "Display name", .name = "Name", .section = "general", .command = "item.name"},
        {.id = "enabled",
         .caption = "Enabled",
         .section = "general",
         .editor = PropertyEditor::checkbox,
         .command = "item.enabled",
         .reset = true},
        {.id = "amount",
         .caption = "Amount",
         .section = "general",
         .editor = PropertyEditor::slider,
         .command = "item.amount",
         .slider = {0, 100, 5},
         .reset = 50},
        {.id = "scale",
         .caption = "Scale",
         .section = "general",
         .editor = PropertyEditor::number,
         .command = "item.scale",
         .number = {0, 10, 0.1},
         .reset = 1.0},
        {.id = "position",
         .caption = "Position",
         .section = "general",
         .editor = PropertyEditor::vector,
         .command = "item.position",
         .number = {-1000, 1000, 0.1},
         .components = {{"x", "X"}, {"y", "Y"}},
         .reset = std::vector<double>{0, 0},
         .hint = "Enter applies."},
        {.id = "notes",
         .caption = "Notes",
         .section = "general",
         .editor = PropertyEditor::multiline,
         .command = "item.notes"},
        {.id = "visibility",
         .caption = "Visibility",
         .section = "display",
         .editor = PropertyEditor::choice,
         .command = "visibility",
         .choices = {{"inherited", "Inherited"}, {"hidden", "Hidden"}},
         .reset = std::string("inherited")},
        {.id = "shadows",
         .caption = "Shadows",
         .name = "Cast shadows",
         .section = "display",
         .editor = PropertyEditor::toggle,
         .command = "item.shadows",
         .reset = true},
        {.id = "purpose",
         .caption = "Purpose",
         .section = "display",
         .editor = PropertyEditor::combo,
         .command = "purpose",
         .choices = {{"default", "Default"}, {"render", "Render"}},
         .reset = std::string("default")},
        {.id = "color",
         .caption = "Color",
         .name = "Display color",
         .section = "display",
         .editor = PropertyEditor::color,
         .command = "color",
         .reset = gray},
        {.id = "material",
         .caption = "Material",
         .section = "display",
         .editor = PropertyEditor::searchable_combo,
         .command = "material",
         .choices = {{"none", "None"}, {"brick", "Brick"}, {"brushed", "Brushed metal"}, {"painted", "Painted metal"}},
         .reset = std::string("none")},
        {.id = "texture",
         .caption = "Texture",
         .section = "display",
         .editor = PropertyEditor::file_path,
         .command = "texture",
         .file = {FileDialogMode::open_file, "Choose texture", {{"Images", {"png", "jpg"}}}},
         .reset = std::string()},
    };
}

TextEditState text(std::uint64_t owner, std::string value, TextLines lines = TextLines::single) {
    return take(make_text_edit_state(owner, std::move(value), lines));
}
NumberObservation number(std::uint64_t owner, double value) { return {value, text(owner, format_number(value))}; }

PropertyObservations observed() {
    return {{"name", text(1, "Cube")},
            {"enabled", true},
            {"amount", 50},
            {"scale", number(2, 1)},
            {"position", std::vector<NumberObservation>{number(3, 0), number(4, 0)}},
            {"notes", text(5, "Line", TextLines::multiple)},
            {"visibility", std::string("inherited")},
            {"shadows", true},
            {"purpose", std::string("default")},
            {"color", gray},
            {"material", std::string("none")},
            {"texture", text(8, "")}};
}

const UiNode* find(const UiNode& node, std::string_view id) {
    if (node.id == id) return &node;
    for (const auto& child : node.children)
        if (const auto* found = find(child, id)) return found;
    return nullptr;
}

void schema_contract() {
    const auto schema = take(PropertySchema::create(sections, declared()));
    check(schema.properties().size() == 12 && schema.sections().size() == 2 && schema.find("scale") &&
              schema.find("scale")->editor == PropertyEditor::number && !schema.find("Scale"),
          "A schema must keep its sections and properties and find properties by exact ID");
    const std::vector<std::string> expected{
        "item.name",       "item.enabled",     "item.amount",          "item.scale",        "item.position.x",
        "item.position.y", "item.notes",       "visibility.inherited", "visibility.hidden", "item.shadows",
        "purpose.toggle",  "purpose.default",  "purpose.render",       "color.toggle",      "color.area",
        "color.hue",       "material.search",  "material.toggle",      "material.active",   "material.none",
        "material.brick",  "material.brushed", "material.painted",     "texture",           "texture.browse"};
    check(schema.actions() == expected, "Every editor must form its actions from the base command in order");
    check(take(PropertySchema::create({}, {{.id = "a", .caption = "A", .command = "a"}})).sections().empty(),
          "A schema without sections must accept properties without one");
}

// Each change to one property must reject with the named code at its path.
void schema_rejection() {
    const auto rejects = [](auto change, std::string_view code, std::string_view path, std::string_view message) {
        auto properties = declared();
        auto declared_sections = sections;
        change(properties, declared_sections);
        const auto result = PropertySchema::create(declared_sections, properties);
        check(!result && has(result.diagnostics, code, path), message);
    };
    using Properties = std::vector<ReflectedProperty>;
    using Sections = std::vector<PropertySection>;
    rejects([](Properties& p, Sections&) { p[1].id = "name"; }, "property_schema_id", "/properties/1/id",
            "Duplicate property IDs must reject");
    rejects([](Properties& p, Sections&) { p[0].id.clear(); }, "property_schema_id", "/properties/0/id",
            "An empty property ID must reject");
    rejects([](Properties& p, Sections&) { p[0].caption.clear(); }, "property_schema_caption", "/properties/0/caption",
            "An empty caption must reject");
    rejects([](Properties& p, Sections&) { p[0].command.clear(); }, "property_schema_command", "/properties/0/command",
            "An empty command must reject");
    rejects([](Properties& p, Sections&) { p[0].section = "missing"; }, "property_schema_section",
            "/properties/0/section", "An undeclared section must reject");
    rejects([](Properties&, Sections& s) { s[1].key = "general"; }, "property_schema_section", "/sections/1/key",
            "Duplicate section keys must reject");
    rejects([](Properties&, Sections& s) { s[0].label.clear(); }, "property_schema_section", "/sections/0/label",
            "An empty section label must reject");
    rejects([](Properties&, Sections& s) { s.clear(); }, "property_schema_section", "/properties/0/section",
            "A section without declared sections must reject");
    rejects([](Properties& p, Sections&) { p[2].slider = {0, 100, 7}; }, "property_schema_range",
            "/properties/2/slider", "A slider step that does not divide the range must reject");
    rejects([](Properties& p, Sections&) { p[3].number = {10, 0, 0.1}; }, "property_schema_range",
            "/properties/3/number", "Reversed number bounds must reject");
    rejects([](Properties& p, Sections&) { p[4].number.step = 0; }, "property_schema_range", "/properties/4/number",
            "A zero vector step must reject");
    rejects([](Properties& p, Sections&) { p[6].choices.clear(); }, "property_schema_choices", "/properties/6/choices",
            "A choice editor without choices must reject");
    rejects([](Properties& p, Sections&) { p[6].choices[1].key = "inherited"; }, "property_schema_choices",
            "/properties/6/choices/1", "Duplicate choice keys must reject");
    rejects([](Properties& p, Sections&) { p[8].choices[1].key = "toggle"; }, "property_schema_choices",
            "/properties/8/choices/1", "A combo must reserve the toggle key");
    for (const auto* reserved : {"toggle", "search", "active"})
        rejects([&](Properties& p, Sections&) { p[10].choices[1].key = reserved; }, "property_schema_choices",
                "/properties/10/choices/1", "A searchable combo must reserve the toggle, search and active keys");
    rejects([](Properties& p, Sections&) { p[10].reset = std::string("wood"); }, "property_schema_reset",
            "/properties/10/reset", "A searchable combo reset outside the choices must reject");
    rejects([](Properties& p, Sections&) { p[2].choices = {{"a", "A"}}; }, "property_schema_metadata",
            "/properties/2/choices", "Choices on a slider must reject");
    rejects([](Properties& p, Sections&) { p[3].components = {{"x", "X"}, {"y", "Y"}}; }, "property_schema_metadata",
            "/properties/3/components", "Components on a number must reject");
    rejects([](Properties& p, Sections&) { p[4].components = {{"x", "X"}}; }, "property_schema_components",
            "/properties/4/components", "A one-component vector must reject");
    rejects([](Properties& p, Sections&) { p[4].components[1].label.clear(); }, "property_schema_components",
            "/properties/4/components/1", "A component without a label must reject");
    rejects([](Properties& p, Sections&) { p[1].reset = 1; }, "property_schema_reset", "/properties/1/reset",
            "A checkbox reset of the wrong alternative must reject");
    rejects([](Properties& p, Sections&) { p[2].reset = 52; }, "property_schema_reset", "/properties/2/reset",
            "A slider reset between stops must reject");
    rejects([](Properties& p, Sections&) { p[3].reset = 11.0; }, "property_schema_reset", "/properties/3/reset",
            "A number reset outside the range must reject");
    rejects([](Properties& p, Sections&) { p[4].reset = std::vector<double>{0}; }, "property_schema_reset",
            "/properties/4/reset", "A vector reset of the wrong size must reject");
    rejects([](Properties& p, Sections&) { p[6].reset = std::string("visible"); }, "property_schema_reset",
            "/properties/6/reset", "A reset outside the choices must reject");
    rejects([](Properties& p, Sections&) { p[9].reset = HsvColor{0, 2, 0}; }, "property_schema_reset",
            "/properties/9/reset", "An invalid reset color must reject");
    rejects([](Properties& p, Sections&) { p[5].command = "item.position.x"; }, "property_schema_action",
            "/properties/5/command", "An action formed by two properties must reject");
    rejects([](Properties& p, Sections&) { p[11].file.filters[0].extensions[1] = ".jpg"; }, "property_schema_file",
            "/properties/11/file/filters/0/extensions/1", "A file chooser extension with a dot must reject");
    rejects([](Properties& p, Sections&) { p[11].file.mode = FileDialogMode::choose_folder; }, "property_schema_file",
            "/properties/11/file/filters", "A folder chooser with filters must reject");
    rejects([](Properties& p, Sections&) { p[0].file.title = "Choose"; }, "property_schema_metadata",
            "/properties/0/file", "File chooser options on a text editor must reject");
    rejects([](Properties& p, Sections&) { p[11].reset = true; }, "property_schema_reset", "/properties/11/reset",
            "A file path reset of the wrong alternative must reject");
    rejects([](Properties& p, Sections&) { p[11].command = "material.search"; }, "property_schema_action",
            "/properties/11/command", "A file path command another editor requests must reject");
}

void observation_contract() {
    const auto schema = take(PropertySchema::create(sections, declared()));
    check(check_observations(schema, observed()).empty(), "Fitting observations must pass");
    auto changed = observed();
    changed.erase("notes");
    changed["amount"] = std::string("50");
    changed["position"] = std::vector<NumberObservation>{number(3, 0)};
    changed["extra"] = true;
    const auto diagnostics = check_observations(schema, changed);
    check(diagnostics.size() == 4 && has(diagnostics, "property_observation_missing", "/observations/notes") &&
              has(diagnostics, "property_observation_type", "/observations/amount") &&
              has(diagnostics, "property_observation_components", "/observations/position") &&
              has(diagnostics, "property_observation_unknown", "/observations/extra"),
          "Unfitting observations must be diagnosed by property");

    auto values = observed();
    check(!modified(schema, values), "Observations at their reset values must not be modified");
    auto draft = number(2, 1);
    draft.draft.text = "2";
    check(pending(draft) && !pending(number(2, 1)) && !pending(true),
          "Only a number whose draft differs from its value's text is pending");
    values["scale"] = draft;
    check(modified(schema, values), "A pending draft away from the reset text must be modified");
    values = observed();
    auto position = std::get<std::vector<NumberObservation>>(values["position"]);
    position[1] = number(4, 3);
    values["position"] = position;
    check(pending(values["position"]) == false && modified(*schema.find("position"), values["position"]),
          "A vector component away from its reset value must be modified");
    values = observed();
    values["name"] = text(1, "Renamed");
    values["notes"] = text(5, "Other", TextLines::multiple);
    check(!modified(schema, values), "Properties without a reset value never count as modified");
    for (const auto& [id, value] :
         std::vector<std::pair<std::string, PropertyValue>>{{"enabled", false},
                                                            {"amount", 55},
                                                            {"visibility", std::string("hidden")},
                                                            {"shadows", false},
                                                            {"purpose", std::string("render")},
                                                            {"material", std::string("brick")},
                                                            {"texture", text(8, "brick.png")},
                                                            {"color", HsvColor{0, 0, 0.6}}}) {
        values = observed();
        values[id] = value;
        check(modified(schema, values), "A value other than its reset value must be modified");
    }
}

// The same rows written out by hand with the ordinary widgets.
PropertyFieldParts handwritten(const PropertyObservations& values, std::string_view section,
                               std::optional<std::string_view> open, const TextEditState& query) {
    const auto control = [](const char* id) { return Props{.id = id, .classes = {"control"}}; };
    const auto& position = std::get<std::vector<NumberObservation>>(values.at("position"));
    if (section == "general")
        return {
            {{"Display name",
              "name",
              TextInput("Name", std::get<TextEditState>(values.at("name")), "item.name", {.node = control("name")}),
              {.id = "name-caption"}},
             {Row({Label("Enabled", "enabled")}, {.id = "enabled-caption"}),
              Checkbox("Enabled", std::get<bool>(values.at("enabled")), "item.enabled", {.node = control("enabled")})},
             {"Amount",
              "amount",
              Slider("Amount", std::get<int>(values.at("amount")), {0, 100, 5}, "item.amount",
                     {.node = control("amount")}),
              {.id = "amount-caption"}},
             {"Scale *",
              "scale",
              NumberInput("Scale", std::get<NumberObservation>(values.at("scale")).draft, "item.scale",
                          {.node = control("scale")}),
              {.id = "scale-caption"}},
             {"Position",
              "position-x",
              VectorInput(
                  "Position",
                  {{"x", "X", position[0].draft, "item.position.x"}, {"y", "Y", position[1].draft, "item.position.y"}},
                  {.node = {.id = "position"}}),
              {.id = "position-caption"}},
             InspectorRow(Text("Enter applies.", {.id = "position-hint", .classes = {"muted"}})),
             {"Notes",
              "notes",
              TextEditor("Notes", std::get<TextEditState>(values.at("notes")), "item.notes",
                         {.node = control("notes")}),
              {.id = "notes-caption"}}},
            {}};
    auto purpose = ComboBox(
        "Purpose", "default", {{"default", "Default", "purpose.default"}, {"render", "Render", "purpose.render"}},
        "purpose.toggle", {.node = control("purpose"), .list = {.classes = {"popup"}}, .open = open == "purpose"});
    const bool searching = open == "material";
    auto material = SearchableComboBox(
        "Material", query, "none",
        {{"brushed", "Brushed metal", "material.brushed"}, {"painted", "Painted metal", "material.painted"}},
        {"material.search", "material.toggle", "material.active"},
        {.node = control("material"),
         .list = {.classes = {"popup"}},
         .open = searching,
         .active = searching ? std::optional<std::string>("painted") : std::nullopt});
    auto color = ColorPicker("Display color", gray, {"color.toggle", "color.area", "color.hue"},
                             {.node = control("color"), .panel = {.classes = {"popup"}}});
    return {
        {{"Visibility",
          "visibility-option-hidden",
          RadioGroup("Visibility", "hidden",
                     {{"inherited", "Inherited", "visibility.inherited"}, {"hidden", "Hidden", "visibility.hidden"}},
                     {.node = {.id = "visibility", .style = {.direction = FlexDirection::row}}}),
          {.id = "visibility-caption"}},
         {"Shadows",
          "shadows",
          Switch("Cast shadows", true, "item.shadows", {.node = control("shadows")}),
          {.id = "shadows-caption"}},
         {"Purpose", "purpose", purpose.field, {.id = "purpose-caption"}},
         {"Color", "color", color.field, {.id = "color-caption"}},
         {"Material", "material", material.field, {.id = "material-caption"}},
         {"Texture",
          "texture-path",
          FilePathInput("Texture", std::get<TextEditState>(values.at("texture")),
                        {.edit = "texture", .browse = "texture.browse"},
                        {.node = {.id = "texture"}, .status = "File not found", .part_classes = {"control"}}),
          {.id = "texture-caption"}}},
        {purpose.list, color.panel, material.list}};
}

void generated_fields() {
    const auto schema = take(PropertySchema::create(sections, declared()));
    const auto actions = schema.actions();
    const ValidationContext context{{actions.begin(), actions.end()}};
    auto values = observed();
    auto scale = std::get<NumberObservation>(values["scale"]);
    scale.draft.text = "2.5";
    values["scale"] = scale;
    values["visibility"] = std::string("hidden");
    std::map<std::string, Element, std::less<>> captions;
    captions.emplace("enabled", Row({Label("Enabled", "enabled")}, {.id = "enabled-caption"}));
    // A typed query: the list shows only its matches.
    const auto query = text(6, "metal");
    const PropertyFieldsProps common{.control_classes = {"control"},
                                     .popup = {.classes = {"popup"}},
                                     .queries = {{"material", query}},
                                     .hint_classes = {"muted"},
                                     .captions = captions,
                                     .styles = {{"visibility", {.direction = FlexDirection::row}}},
                                     .statuses = {{"texture", "File not found"}}};
    const PropertyGridProps grid{.node = {.id = "properties"}, .caption_classes = {"muted"}};
    Session ui;
    for (const std::optional<std::string_view> open :
         {std::optional<std::string_view>{}, std::optional<std::string_view>{"purpose"},
          std::optional<std::string_view>{"material"}}) {
        for (const auto* section : {"general", "display"}) {
            auto props = common;
            props.section = section;
            if (open) props.open = std::string(*open);
            if (open == "material") props.active = "painted";
            const auto compose = [&](PropertyFieldParts parts) {
                std::vector<Element> root{PropertyGrid(std::move(parts.rows), grid)};
                for (auto& layer : parts.layers) root.push_back(std::move(layer));
                return take(ui.lower(Column(std::move(root)), context));
            };
            auto parts = take(PropertyFields(schema, values, props));
            check(std::string_view(section) == "display" ? parts.layers.size() == 3 && parts.rows.size() == 6
                                                         : parts.layers.empty() && parts.rows.size() == 7,
                  "Every property must generate one row, a hint its own row, and popups their layers");
            const auto generated = compose(std::move(parts));
            const auto expected = compose(handwritten(values, section, open, query));
            check(generated.document == expected.document && generated.styles == expected.styles,
                  "Generated fields must equal the same widgets composed by hand");
        }
    }

    const auto lowered =
        take(ui.lower(PropertyGrid(take(PropertyFields(schema, values, {.section = "general"})).rows, grid), context));
    const auto closed =
        take(PropertyFields(schema, values, {.section = "display", .queries = {{"material", text(6, "None")}}}));
    const auto shown = take(ui.lower(Column({PropertyGrid(closed.rows, grid), closed.layers.back()}), context));
    check(find(shown.document.root, "material-list")->children.size() == 5,
          "A query equal to the chosen label shows every choice");
    const auto& root = lowered.document.root;
    const auto* caption = find(root, "scale-caption");
    const auto* position = find(root, "position-caption");
    check(caption && caption->properties.at("text") == Property{std::string("Scale *")} &&
              caption->properties.at("label_for") == Property{NodeReference{"scale"}} && position &&
              position->properties.at("label_for") == Property{NodeReference{"position-x"}},
          "Captions must mark pending numbers and name each editor's first Tab stop");
    check(find(root, "name")->classes.empty() && find(root, "amount-track") && find(root, "position-y") &&
              find(root, "position-y")->events.at("activate") == "item.position.y" && !find(root, "visibility"),
          "Without control classes, editors keep only their own IDs and a section composes only its properties");
    const auto every = take(PropertyFields(schema, values, {.queries = {{"material", query}}}));
    check(every.rows.size() == 13 && every.layers.size() == 3, "An empty section must compose every property");
}

void fields_rejection() {
    const auto schema = take(PropertySchema::create(sections, declared()));
    auto values = observed();
    values.erase("amount");
    const auto missing = PropertyFields(schema, values);
    check(!missing && has(missing.diagnostics, "property_observation_missing", "/observations/amount"),
          "Fields must reject missing observations");
    const auto section = PropertyFields(schema, observed(), {.section = "absent"});
    check(!section && has(section.diagnostics, "property_fields_section", "/section"),
          "Fields must reject an undeclared section");
    PropertyFieldsProps captions;
    captions.captions.emplace("absent", Text("Absent"));
    const auto caption = PropertyFields(schema, observed(), captions);
    check(!caption && has(caption.diagnostics, "property_fields_caption", "/captions/absent"),
          "Fields must reject a caption for an unknown property");
    PropertyFieldsProps styles;
    styles.styles.emplace("absent", StyleDeclarations{});
    const auto style = PropertyFields(schema, observed(), styles);
    check(!style && has(style.diagnostics, "property_fields_style", "/styles/absent"),
          "Fields must reject a style for an unknown property");
    for (const auto* open : {"scale", "absent"}) {
        const auto result = PropertyFields(schema, observed(), {.open = std::string(open)});
        check(!result && has(result.diagnostics, "property_fields_open", "/open"),
              "Fields must open only a combo, searchable combo or color popup");
    }
    const auto unqueried = PropertyFields(schema, observed(), {.section = "display"});
    check(!unqueried && has(unqueried.diagnostics, "property_fields_query", "/queries/material"),
          "Fields must reject a composed searchable combo without a query");
    check(PropertyFields(schema, observed(), {.section = "general"}).value.has_value(),
          "A section without the searchable combo needs no query");
    const auto status = PropertyFields(schema, observed(), {.section = "general", .statuses = {{"name", "Missing"}}});
    check(!status && has(status.diagnostics, "property_fields_status", "/statuses/name"),
          "Fields must reject a status for anything but a file path property");
    const auto stray =
        PropertyFields(schema, observed(), {.queries = {{"material", text(6, "")}, {"purpose", text(7, "")}}});
    check(!stray && has(stray.diagnostics, "property_fields_query", "/queries/purpose"),
          "Fields must reject a query for another property");
}

} // namespace

int main() {
    try {
        schema_contract();
        schema_rejection();
        observation_contract();
        generated_fields();
        fields_rejection();
        std::cout << "Property reflection schema, observation and Inspector field checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
