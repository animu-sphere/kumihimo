#include <kumihimo/ui/property_metadata.hpp>
#include <kumihimo/ui/serialization.hpp>
#include "../check.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <set>
#include <string>

using kumihimo::test::check;
using kumihimo::test::has;

namespace {

constexpr std::array types{kumihimo::PropertyType::boolean, kumihimo::PropertyType::number,
                           kumihimo::PropertyType::string, kumihimo::PropertyType::reference};
constexpr std::array kinds{kumihimo::NodeKind::box, kumihimo::NodeKind::text};

// A valid sample of each type and its canonical JSON v1 encoding.
kumihimo::Property sample(kumihimo::PropertyType type) {
    switch (type) {
        case kumihimo::PropertyType::boolean:
            return true;
        case kumihimo::PropertyType::number:
            return 2.5;
        case kumihimo::PropertyType::string:
            return std::string("bottom");
        case kumihimo::PropertyType::reference:
            return kumihimo::NodeReference{"target"};
    }
    return false;
}
std::string encoded(kumihimo::PropertyType type) {
    switch (type) {
        case kumihimo::PropertyType::boolean:
            return "true";
        case kumihimo::PropertyType::number:
            return "2.5";
        case kumihimo::PropertyType::string:
            return "\"bottom\"";
        case kumihimo::PropertyType::reference:
            return R"({"ref":"target"})";
    }
    return {};
}

// Root Box "target" with one child of `kind`; the child satisfies every other required property.
kumihimo::UiDocument document(kumihimo::NodeKind kind, std::string_view except) {
    kumihimo::UiDocument result;
    result.root.id = "target";
    kumihimo::UiNode child;
    child.id = "child";
    child.kind = kind;
    if (except == "collection_role" || except == "selected" || except == "expanded" || except == "tree_parent") {
        result.root.properties["collection_role"] = std::string("tree");
        if (kind == kumihimo::NodeKind::box && except != "collection_role")
            child.properties["collection_role"] = std::string("tree_item");
        if (except == "tree_parent") {
            kumihimo::UiNode parent;
            parent.id = "parent";
            parent.properties["collection_role"] = std::string("tree_item");
            parent.properties["expanded"] = true;
            result.root.children.push_back(std::move(parent));
        }
    }
    if ((except == "item_count" || except == "multiselectable") && kind == kumihimo::NodeKind::box)
        child.properties["collection_role"] = std::string("list");
    if (except == "item_position") {
        result.root.properties["collection_role"] = std::string("list");
        if (kind == kumihimo::NodeKind::box) child.properties["collection_role"] = std::string("list_item");
    }
    for (const auto& descriptor : kumihimo::property_descriptors()) {
        if (descriptor.name != except && kumihimo::contains(descriptor.required, kind))
            child.properties.emplace(descriptor.name, sample(descriptor.type));
    }
    result.root.children.push_back(std::move(child));
    return result;
}

void descriptor_table() {
    const auto descriptors = kumihimo::property_descriptors();
    check(descriptors.size() == 39, "Descriptor vocabulary size differs");
    std::set<std::string_view> names;
    for (const auto& descriptor : descriptors) {
        check(!descriptor.name.empty() && names.insert(descriptor.name).second, "Descriptor names must be unique");
        check(kumihimo::find_property_descriptor(descriptor.name) == &descriptor, "Lookup must return the table entry");
        check(descriptor.accepted != kumihimo::NodeKinds::none, "Descriptor accepts no node kind");
        check((static_cast<unsigned>(descriptor.required) & ~static_cast<unsigned>(descriptor.accepted)) == 0,
              "Required kinds must be accepted");
        check(descriptor.stages != kumihimo::PropertyStages::none, "Authored properties must affect a stage");
        if (descriptor.absent_value)
            check(descriptor.required != descriptor.accepted &&
                      kumihimo::property_type(*descriptor.absent_value) == descriptor.type,
                  "Absent value must match the descriptor type");
    }
    check(std::is_sorted(descriptors.begin(), descriptors.end(),
                         [](const auto& a, const auto& b) { return a.name < b.name; }),
          "Descriptors must be ordered by name");
    for (const auto name : {kumihimo::property_names::text, kumihimo::property_names::focusable,
                            kumihimo::property_names::disabled, kumihimo::property_names::label_for,
                            kumihimo::property_names::labelled_by, kumihimo::property_names::separator})
        check(names.contains(name), "Named property lacks a descriptor");
    check(!kumihimo::find_property_descriptor("Text") && !kumihimo::find_property_descriptor(""),
          "Lookup must be exact and case-sensitive");

    const auto& text = *kumihimo::find_property_descriptor(kumihimo::property_names::text);
    check(text.type == kumihimo::PropertyType::string && text.required == kumihimo::NodeKinds::text &&
              kumihimo::affects(text.stages, kumihimo::PropertyStages::layout) &&
              kumihimo::affects(text.stages, kumihimo::PropertyStages::paint) &&
              kumihimo::affects(text.stages, kumihimo::PropertyStages::semantics),
          "Text descriptor differs");
    const auto& disabled = *kumihimo::find_property_descriptor(kumihimo::property_names::disabled);
    check(kumihimo::affects(disabled.stages, kumihimo::PropertyStages::input),
          "Disabled must invalidate input targeting");
    const auto& label_for = *kumihimo::find_property_descriptor(kumihimo::property_names::label_for);
    check(label_for.type == kumihimo::PropertyType::reference && label_for.accepted == kumihimo::NodeKinds::text &&
              label_for.stages == kumihimo::PropertyStages::input,
          "label_for must be a Text-only reference affecting input");
    const auto& texture = *kumihimo::find_property_descriptor(kumihimo::property_names::external_texture);
    check(texture.type == kumihimo::PropertyType::string && texture.accepted == kumihimo::NodeKinds::box &&
              kumihimo::affects(texture.stages, kumihimo::PropertyStages::paint) &&
              kumihimo::affects(texture.stages, kumihimo::PropertyStages::semantics) && !texture.absent_value,
          "external_texture must be a Box-only slot affecting paint and semantics");
    const auto& fit = *kumihimo::find_property_descriptor(kumihimo::property_names::external_texture_fit);
    check(fit.absent_value == kumihimo::Property{std::string("fill")} && fit.stages == kumihimo::PropertyStages::paint,
          "external_texture_fit defaults to fill and affects paint only");
    const auto& progress = *kumihimo::find_property_descriptor(kumihimo::property_names::progress_bar);
    const auto& fraction = *kumihimo::find_property_descriptor(kumihimo::property_names::progress_value);
    check(progress.type == kumihimo::PropertyType::boolean && progress.accepted == kumihimo::NodeKinds::box &&
              progress.absent_value == kumihimo::Property{false} &&
              progress.stages == kumihimo::PropertyStages::semantics &&
              fraction.type == kumihimo::PropertyType::number && fraction.accepted == kumihimo::NodeKinds::box &&
              !fraction.absent_value && fraction.stages == kumihimo::PropertyStages::semantics,
          "progress_bar is a Box marker and progress_value its optional fraction, both affecting semantics");
    const auto& live = *kumihimo::find_property_descriptor(kumihimo::property_names::live_region);
    check(live.type == kumihimo::PropertyType::string && live.accepted == kumihimo::NodeKinds::box &&
              !live.absent_value && live.stages == kumihimo::PropertyStages::semantics,
          "live_region is an optional Box string affecting semantics only");
    const auto& vector = *kumihimo::find_property_descriptor(kumihimo::property_names::vector_image);
    check(vector.type == kumihimo::PropertyType::string && vector.accepted == kumihimo::NodeKinds::box &&
              !vector.absent_value && vector.stages == kumihimo::PropertyStages::paint,
          "vector_image is an optional Box string affecting paint only");
    const auto& focusable = *kumihimo::find_property_descriptor(kumihimo::property_names::focusable);
    check(kumihimo::affects(focusable.stages, kumihimo::PropertyStages::input),
          "Focusable must invalidate focus eligibility");
}

// Every descriptor/kind/type combination must agree with validation and JSON v1 encoding.
void validation_and_encoding_agreement() {
    const kumihimo::ValidationContext toggle_actions{{"toggle"}};
    for (const auto& descriptor : kumihimo::property_descriptors()) {
        const auto child_index = descriptor.name == "tree_parent" ? 1u : 0u;
        const auto path =
            "/root/children/" + std::to_string(child_index) + "/properties/" + std::string(descriptor.name);
        for (const auto kind : kinds) {
            for (const auto type : types) {
                auto candidate = document(kind, descriptor.name);
                if (kind == kumihimo::NodeKind::box && (descriptor.name == "popup_x" || descriptor.name == "popup_y")) {
                    candidate.root.children[child_index].properties["popup_anchor"] = std::string("target");
                    candidate.root.children[child_index]
                        .properties[descriptor.name == "popup_x" ? "popup_y" : "popup_x"] = 2.5;
                }
                if (kind == kumihimo::NodeKind::box && descriptor.name.starts_with("drag_preview_")) {
                    // A drag preview pairs its pointer coordinates; an offset needs both.
                    auto& properties = candidate.root.children[child_index].properties;
                    for (const auto* name : {"drag_preview_x", "drag_preview_y"})
                        if (descriptor.name != name) properties[name] = 2.5;
                }
                if (kind == kumihimo::NodeKind::box && descriptor.name.starts_with("floating")) {
                    // A floating panel is a Portal with an ID that pairs its coordinates.
                    auto& node = candidate.root.children[child_index];
                    if (!node.id) node.id = "floating-panel";
                    node.properties["portal"] = true;
                    if (descriptor.name != "floating") {
                        node.properties["floating"] = true;
                        node.properties[descriptor.name == "floating_x" ? "floating_y" : "floating_x"] = 2.5;
                    }
                }
                auto value = sample(type);
                auto encoding = encoded(type);
                if (descriptor.name == "collection_role" && type == kumihimo::PropertyType::string) {
                    value = std::string("tree_item");
                    encoding = "\"tree_item\"";
                }
                if (descriptor.name == "external_texture_fit" && type == kumihimo::PropertyType::string) {
                    value = std::string("cover");
                    encoding = "\"cover\"";
                }
                if (descriptor.name == "live_region" && type == kumihimo::PropertyType::string) {
                    value = std::string("alert");
                    encoding = "\"alert\"";
                }
                if (descriptor.name == "progress_value" && type == kumihimo::PropertyType::number) {
                    // A completed fraction lies in [0, 1] on a progress_bar Box.
                    value = 0.5;
                    encoding = "0.5";
                    candidate.root.children[child_index].properties["progress_bar"] = true;
                }
                if (descriptor.name == "toggle_role" && type == kumihimo::PropertyType::string) {
                    // A valid toggle also needs its checked state and command.
                    value = std::string("switch");
                    encoding = "\"switch\"";
                    candidate.root.children[child_index].properties["selected"] = false;
                    candidate.root.children[child_index].events["activate"] = "toggle";
                }
                if ((descriptor.name == "edit_role" || descriptor.name == "edit_value") &&
                    type == kumihimo::PropertyType::string) {
                    // An input pairs its role with its presented value and needs a command.
                    auto& node = candidate.root.children[child_index];
                    node.properties["edit_role"] = std::string("number_input");
                    node.properties["edit_value"] = std::string("1.5");
                    node.events["activate"] = "toggle";
                    if (descriptor.name == "edit_role") {
                        value = std::string("number_input");
                        encoding = "\"number_input\"";
                    }
                }
                if ((descriptor.name == "item_count" || descriptor.name == "item_position") &&
                    type == kumihimo::PropertyType::number) {
                    // Logical counts and positions are whole numbers; a position needs its collection's count.
                    value = 2.0;
                    encoding = "2";
                    if (descriptor.name == "item_position") candidate.root.properties["item_count"] = 3.0;
                }
                if (descriptor.name == "vector_image" && type == kumihimo::PropertyType::string) {
                    value = std::string("<svg viewBox='0 0 1 1'/>");
                    encoding = "\"<svg viewBox='0 0 1 1'/>\"";
                }
                if (descriptor.name == "tree_parent" && type == kumihimo::PropertyType::reference) {
                    value = kumihimo::NodeReference{"parent"};
                    encoding = R"({"ref":"parent"})";
                }
                candidate.root.children[child_index].properties.insert_or_assign(std::string(descriptor.name), value);
                const auto errors = kumihimo::validate(candidate, toggle_actions);
                if (!kumihimo::contains(descriptor.accepted, kind)) {
                    check(has(errors, "unknown_property", path), "Unaccepted node kind must reject the property");
                } else if (type != descriptor.type) {
                    check(has(errors, "property_type", path), "Mismatched type must be rejected without coercion");
                } else {
                    check(errors.empty(), "Descriptor-typed value must validate");
                    const auto saved = kumihimo::save_document(candidate, toggle_actions);
                    check(saved && saved.value->find('"' + std::string(descriptor.name) + "\":" + encoding) !=
                                       std::string::npos,
                          "Encoded name/value differs from the descriptor");
                    const auto loaded = kumihimo::load_document(*saved.value, toggle_actions);
                    check(loaded && *loaded.value == candidate, "Descriptor-typed value must round trip");
                }
            }
            const auto absent = document(kind, descriptor.name);
            const auto errors = kumihimo::validate(absent);
            if (kumihimo::contains(descriptor.required, kind)) {
                check(has(errors, "missing_property", path), "Required property absence must be rejected");
            } else {
                check(errors.empty(), "Optional property absence must validate");
                const auto* value = kumihimo::effective_property(absent.root.children[child_index], descriptor.name);
                check(descriptor.absent_value ? value == &*descriptor.absent_value : value == nullptr,
                      "Effective absent value must come from the descriptor");
                const auto restored = kumihimo::load_document(*kumihimo::save_document(absent).value);
                check(restored && !restored.value->root.children[child_index].properties.contains(descriptor.name),
                      "Absent values must not be materialized");
            }
        }
    }
    kumihimo::UiNode authored;
    authored.properties[std::string(kumihimo::property_names::focusable)] = true;
    check(*kumihimo::effective_property(authored, kumihimo::property_names::focusable) == kumihimo::Property{true},
          "Authored value must override the absent value");
    check(!kumihimo::effective_property(authored, "unknown"), "Unknown absent property has no effective value");
}

} // namespace

int main() {
    try {
        descriptor_table();
        validation_and_encoding_agreement();
        std::cout << "Property descriptor, validation, default, and encoding agreement checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
