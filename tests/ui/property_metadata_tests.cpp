#include <tessera/ui/property_metadata.hpp>
#include <tessera/ui/serialization.hpp>
#include "../check.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <set>
#include <string>

using tessera::test::check;
using tessera::test::has;

namespace {

constexpr std::array types{tessera::PropertyType::boolean, tessera::PropertyType::number, tessera::PropertyType::string,
                           tessera::PropertyType::reference};
constexpr std::array kinds{tessera::NodeKind::box, tessera::NodeKind::text};

// A valid sample of each type and its canonical JSON v1 encoding.
tessera::Property sample(tessera::PropertyType type) {
    switch (type) {
        case tessera::PropertyType::boolean:
            return true;
        case tessera::PropertyType::number:
            return 2.5;
        case tessera::PropertyType::string:
            return std::string("bottom");
        case tessera::PropertyType::reference:
            return tessera::NodeReference{"target"};
    }
    return false;
}
std::string encoded(tessera::PropertyType type) {
    switch (type) {
        case tessera::PropertyType::boolean:
            return "true";
        case tessera::PropertyType::number:
            return "2.5";
        case tessera::PropertyType::string:
            return "\"bottom\"";
        case tessera::PropertyType::reference:
            return R"({"ref":"target"})";
    }
    return {};
}

// Root Box "target" with one child of `kind`; the child satisfies every other required property.
tessera::UiDocument document(tessera::NodeKind kind, std::string_view except) {
    tessera::UiDocument result;
    result.root.id = "target";
    tessera::UiNode child;
    child.id = "child";
    child.kind = kind;
    if (except == "collection_role" || except == "selected" || except == "expanded" || except == "tree_parent") {
        result.root.properties["collection_role"] = std::string("tree");
        if (kind == tessera::NodeKind::box && except != "collection_role")
            child.properties["collection_role"] = std::string("tree_item");
        if (except == "tree_parent") {
            tessera::UiNode parent;
            parent.id = "parent";
            parent.properties["collection_role"] = std::string("tree_item");
            parent.properties["expanded"] = true;
            result.root.children.push_back(std::move(parent));
        }
    }
    if ((except == "item_count" || except == "multiselectable") && kind == tessera::NodeKind::box)
        child.properties["collection_role"] = std::string("list");
    if (except == "item_position") {
        result.root.properties["collection_role"] = std::string("list");
        if (kind == tessera::NodeKind::box) child.properties["collection_role"] = std::string("list_item");
    }
    for (const auto& descriptor : tessera::property_descriptors()) {
        if (descriptor.name != except && tessera::contains(descriptor.required, kind))
            child.properties.emplace(descriptor.name, sample(descriptor.type));
    }
    result.root.children.push_back(std::move(child));
    return result;
}

void descriptor_table() {
    const auto descriptors = tessera::property_descriptors();
    check(descriptors.size() == 33, "Descriptor vocabulary size differs");
    std::set<std::string_view> names;
    for (const auto& descriptor : descriptors) {
        check(!descriptor.name.empty() && names.insert(descriptor.name).second, "Descriptor names must be unique");
        check(tessera::find_property_descriptor(descriptor.name) == &descriptor, "Lookup must return the table entry");
        check(descriptor.accepted != tessera::NodeKinds::none, "Descriptor accepts no node kind");
        check((static_cast<unsigned>(descriptor.required) & ~static_cast<unsigned>(descriptor.accepted)) == 0,
              "Required kinds must be accepted");
        check(descriptor.stages != tessera::PropertyStages::none, "Authored properties must affect a stage");
        if (descriptor.absent_value)
            check(descriptor.required != descriptor.accepted &&
                      tessera::property_type(*descriptor.absent_value) == descriptor.type,
                  "Absent value must match the descriptor type");
    }
    check(std::is_sorted(descriptors.begin(), descriptors.end(),
                         [](const auto& a, const auto& b) { return a.name < b.name; }),
          "Descriptors must be ordered by name");
    for (const auto name :
         {tessera::property_names::text, tessera::property_names::focusable, tessera::property_names::disabled,
          tessera::property_names::label_for, tessera::property_names::labelled_by, tessera::property_names::separator})
        check(names.contains(name), "Named property lacks a descriptor");
    check(!tessera::find_property_descriptor("Text") && !tessera::find_property_descriptor(""),
          "Lookup must be exact and case-sensitive");

    const auto& text = *tessera::find_property_descriptor(tessera::property_names::text);
    check(text.type == tessera::PropertyType::string && text.required == tessera::NodeKinds::text &&
              tessera::affects(text.stages, tessera::PropertyStages::layout) &&
              tessera::affects(text.stages, tessera::PropertyStages::paint) &&
              tessera::affects(text.stages, tessera::PropertyStages::semantics),
          "Text descriptor differs");
    const auto& disabled = *tessera::find_property_descriptor(tessera::property_names::disabled);
    check(tessera::affects(disabled.stages, tessera::PropertyStages::input),
          "Disabled must invalidate input targeting");
    const auto& label_for = *tessera::find_property_descriptor(tessera::property_names::label_for);
    check(label_for.type == tessera::PropertyType::reference && label_for.accepted == tessera::NodeKinds::text &&
              label_for.stages == tessera::PropertyStages::input,
          "label_for must be a Text-only reference affecting input");
    const auto& texture = *tessera::find_property_descriptor(tessera::property_names::external_texture);
    check(texture.type == tessera::PropertyType::string && texture.accepted == tessera::NodeKinds::box &&
              tessera::affects(texture.stages, tessera::PropertyStages::paint) &&
              tessera::affects(texture.stages, tessera::PropertyStages::semantics) && !texture.absent_value,
          "external_texture must be a Box-only slot affecting paint and semantics");
    const auto& fit = *tessera::find_property_descriptor(tessera::property_names::external_texture_fit);
    check(fit.absent_value == tessera::Property{std::string("fill")} && fit.stages == tessera::PropertyStages::paint,
          "external_texture_fit defaults to fill and affects paint only");
    const auto& progress = *tessera::find_property_descriptor(tessera::property_names::progress_bar);
    const auto& fraction = *tessera::find_property_descriptor(tessera::property_names::progress_value);
    check(progress.type == tessera::PropertyType::boolean && progress.accepted == tessera::NodeKinds::box &&
              progress.absent_value == tessera::Property{false} &&
              progress.stages == tessera::PropertyStages::semantics && fraction.type == tessera::PropertyType::number &&
              fraction.accepted == tessera::NodeKinds::box && !fraction.absent_value &&
              fraction.stages == tessera::PropertyStages::semantics,
          "progress_bar is a Box marker and progress_value its optional fraction, both affecting semantics");
    const auto& live = *tessera::find_property_descriptor(tessera::property_names::live_region);
    check(live.type == tessera::PropertyType::string && live.accepted == tessera::NodeKinds::box &&
              !live.absent_value && live.stages == tessera::PropertyStages::semantics,
          "live_region is an optional Box string affecting semantics only");
    const auto& focusable = *tessera::find_property_descriptor(tessera::property_names::focusable);
    check(tessera::affects(focusable.stages, tessera::PropertyStages::input),
          "Focusable must invalidate focus eligibility");
}

// Every descriptor/kind/type combination must agree with validation and JSON v1 encoding.
void validation_and_encoding_agreement() {
    const tessera::ValidationContext toggle_actions{{"toggle"}};
    for (const auto& descriptor : tessera::property_descriptors()) {
        const auto child_index = descriptor.name == "tree_parent" ? 1u : 0u;
        const auto path =
            "/root/children/" + std::to_string(child_index) + "/properties/" + std::string(descriptor.name);
        for (const auto kind : kinds) {
            for (const auto type : types) {
                auto candidate = document(kind, descriptor.name);
                if (kind == tessera::NodeKind::box && (descriptor.name == "popup_x" || descriptor.name == "popup_y")) {
                    candidate.root.children[child_index].properties["popup_anchor"] = std::string("target");
                    candidate.root.children[child_index]
                        .properties[descriptor.name == "popup_x" ? "popup_y" : "popup_x"] = 2.5;
                }
                if (kind == tessera::NodeKind::box && descriptor.name.starts_with("drag_preview_")) {
                    // A drag preview pairs its pointer coordinates; an offset needs both.
                    auto& properties = candidate.root.children[child_index].properties;
                    for (const auto* name : {"drag_preview_x", "drag_preview_y"})
                        if (descriptor.name != name) properties[name] = 2.5;
                }
                auto value = sample(type);
                auto encoding = encoded(type);
                if (descriptor.name == "collection_role" && type == tessera::PropertyType::string) {
                    value = std::string("tree_item");
                    encoding = "\"tree_item\"";
                }
                if (descriptor.name == "external_texture_fit" && type == tessera::PropertyType::string) {
                    value = std::string("cover");
                    encoding = "\"cover\"";
                }
                if (descriptor.name == "live_region" && type == tessera::PropertyType::string) {
                    value = std::string("alert");
                    encoding = "\"alert\"";
                }
                if (descriptor.name == "progress_value" && type == tessera::PropertyType::number) {
                    // A completed fraction lies in [0, 1] on a progress_bar Box.
                    value = 0.5;
                    encoding = "0.5";
                    candidate.root.children[child_index].properties["progress_bar"] = true;
                }
                if (descriptor.name == "toggle_role" && type == tessera::PropertyType::string) {
                    // A valid toggle also needs its checked state and command.
                    value = std::string("switch");
                    encoding = "\"switch\"";
                    candidate.root.children[child_index].properties["selected"] = false;
                    candidate.root.children[child_index].events["activate"] = "toggle";
                }
                if ((descriptor.name == "edit_role" || descriptor.name == "edit_value") &&
                    type == tessera::PropertyType::string) {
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
                    type == tessera::PropertyType::number) {
                    // Logical counts and positions are whole numbers; a position needs its collection's count.
                    value = 2.0;
                    encoding = "2";
                    if (descriptor.name == "item_position") candidate.root.properties["item_count"] = 3.0;
                }
                if (descriptor.name == "tree_parent" && type == tessera::PropertyType::reference) {
                    value = tessera::NodeReference{"parent"};
                    encoding = R"({"ref":"parent"})";
                }
                candidate.root.children[child_index].properties.insert_or_assign(std::string(descriptor.name), value);
                const auto errors = tessera::validate(candidate, toggle_actions);
                if (!tessera::contains(descriptor.accepted, kind)) {
                    check(has(errors, "unknown_property", path), "Unaccepted node kind must reject the property");
                } else if (type != descriptor.type) {
                    check(has(errors, "property_type", path), "Mismatched type must be rejected without coercion");
                } else {
                    check(errors.empty(), "Descriptor-typed value must validate");
                    const auto saved = tessera::save_document(candidate, toggle_actions);
                    check(saved && saved.value->find('"' + std::string(descriptor.name) + "\":" + encoding) !=
                                       std::string::npos,
                          "Encoded name/value differs from the descriptor");
                    const auto loaded = tessera::load_document(*saved.value, toggle_actions);
                    check(loaded && *loaded.value == candidate, "Descriptor-typed value must round trip");
                }
            }
            const auto absent = document(kind, descriptor.name);
            const auto errors = tessera::validate(absent);
            if (tessera::contains(descriptor.required, kind)) {
                check(has(errors, "missing_property", path), "Required property absence must be rejected");
            } else {
                check(errors.empty(), "Optional property absence must validate");
                const auto* value = tessera::effective_property(absent.root.children[child_index], descriptor.name);
                check(descriptor.absent_value ? value == &*descriptor.absent_value : value == nullptr,
                      "Effective absent value must come from the descriptor");
                const auto restored = tessera::load_document(*tessera::save_document(absent).value);
                check(restored && !restored.value->root.children[child_index].properties.contains(descriptor.name),
                      "Absent values must not be materialized");
            }
        }
    }
    tessera::UiNode authored;
    authored.properties[std::string(tessera::property_names::focusable)] = true;
    check(*tessera::effective_property(authored, tessera::property_names::focusable) == tessera::Property{true},
          "Authored value must override the absent value");
    check(!tessera::effective_property(authored, "unknown"), "Unknown absent property has no effective value");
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
