#include <kumihimo/inspection/inspection.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "../detail/checks.hpp"
#include "../detail/paint_order.hpp"
#include <algorithm>
#include <charconv>
#include <utility>

namespace kumihimo {
namespace {

// Half-open with double subtraction, matching hit testing.
bool inside(const Rect& rect, Point point) noexcept {
    const double x = static_cast<double>(point.x) - rect.origin.x;
    const double y = static_cast<double>(point.y) - rect.origin.y;
    return x >= 0 && x < rect.size.width && y >= 0 && y < rect.size.height;
}

// Semantic warnings are located at "/nodes/<preorder index>".
std::optional<std::uint32_t> node_index(std::string_view path) {
    constexpr std::string_view prefix = "/nodes/";
    if (!path.starts_with(prefix)) return std::nullopt;
    path.remove_prefix(prefix.size());
    std::uint32_t index = 0;
    const auto [end, error] = std::from_chars(path.data(), path.data() + path.size(), index);
    // A field below the node, such as /nodes/3/width, belongs to the node.
    if (error != std::errc{} || (end != path.data() + path.size() && *end != '/')) return std::nullopt;
    return index;
}

std::string node_list(const std::vector<std::uint32_t>& matches) {
    std::string result;
    for (const auto index : matches) {
        if (!result.empty()) result += ", ";
        result += "/nodes/" + std::to_string(index);
    }
    return result;
}

} // namespace

std::vector<Diagnostic> validate(const InspectionInput& input) {
    auto errors = validate(SemanticInput{input.tree, input.styles, input.layout, input.focused});
    if (!errors.empty() || !input.sources) return errors;
    return validate_sources(input.tree->document(), *input.sources);
}

Result<InspectionSnapshot> capture_inspection(const InspectionInput& input) {
    auto errors = validate(input);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    // Shares the snapshot validation above, so projection cannot fail here.
    auto semantics = build_semantic_tree({input.tree, input.styles, input.layout, input.focused});

    const auto& tree = *input.tree;
    InspectionSnapshot snapshot;
    snapshot.generation = tree.root().tree;
    snapshot.elements.resize(tree.size());
    for (std::uint32_t i = 0; i < tree.size(); ++i) {
        const NodeHandle handle{snapshot.generation, i};
        const auto& node = *tree.get(handle);
        auto& element = snapshot.elements[i];
        element.kind = node.kind;
        element.id = node.id;
        element.classes = node.classes;
        element.events = node.events;
        for (const auto& descriptor : property_descriptors()) {
            if (!contains(descriptor.accepted, node.kind)) continue;
            const auto* value = effective_property(node, descriptor.name);
            element.properties.push_back({std::string(descriptor.name),
                                          value ? std::optional<Property>(*value) : std::nullopt,
                                          node.properties.contains(descriptor.name)});
        }
        element.style = input.styles[i];
        for (const auto child : tree.children(handle)) {
            element.children.push_back(child.index);
            snapshot.elements[child.index].parent = i;
        }
        if (input.sources && (input.sources->nodes[i].mapped || input.sources->nodes[i].has_provenance())) {
            element.source = input.sources->nodes[i];
            if (element.source->mapped && !element.source->file) element.source->file = input.sources->file;
        }
    }
    const auto& boxes = input.layout->boxes;
    const auto& explanations = input.layout->explanations;
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const auto& box = boxes[i];
        snapshot.elements[box.node.index].geometry = {box.visual_bounds(),
                                                      box.visual_padding_box(),
                                                      box.visual_content_box(),
                                                      box.visible,
                                                      box.clip,
                                                      box.scroll,
                                                      i < explanations.size() ? std::optional(explanations[i])
                                                                              : std::nullopt};
    }
    const auto& entries = semantics.value->nodes;
    for (std::uint32_t i = 0; i < entries.size(); ++i) snapshot.elements[entries[i].node.index].semantic = i;
    snapshot.semantics = std::move(*semantics.value);
    snapshot.diagnostics = std::move(semantics.diagnostics);
    // Layout warnings of an explained layout, which gain source offsets with the others.
    for (const auto& explanation : input.layout->explanations)
        snapshot.diagnostics.insert(snapshot.diagnostics.end(), explanation.issues.begin(), explanation.issues.end());
    if (input.sources) {
        snapshot.sources = SourceStatus::mapped;
        snapshot.source_file = input.sources->file;
        for (auto& diagnostic : snapshot.diagnostics) {
            if (const auto index = node_index(diagnostic.path);
                index && *index < tree.size() && input.sources->nodes[*index].mapped)
                diagnostic.byte_offset = input.sources->nodes[*index].span.begin;
        }
    }
    return {std::move(snapshot), {}};
}

Result<NodeHandle> resolve_target(const InspectionSnapshot& snapshot, const InspectionTarget& target,
                                  std::optional<NodeHandle> scope) {
    std::vector<Diagnostic> errors;
    detail::Checker check(errors);
    const auto& elements = snapshot.elements;
    if (scope && (scope->tree != snapshot.generation || scope->index >= elements.size())) {
        check.error("stale_target", "/scope", "Resolve the scope in the captured generation.");
        return {std::nullopt, std::move(errors)};
    }
    // Mark the subtree once; walking ancestors per candidate would be quadratic for deep trees.
    std::vector<bool> included(elements.size(), !scope);
    if (scope) {
        included[scope->index] = true;
        for (std::size_t i = scope->index + 1; i < elements.size(); ++i) {
            const auto parent = elements[i].parent;
            if (parent < i) included[i] = included[parent];
        }
    }
    std::vector<std::uint32_t> matches;
    if (const auto* id = std::get_if<AuthorIdTarget>(&target)) {
        for (std::uint32_t i = 0; i < elements.size(); ++i)
            if (included[i] && elements[i].id == id->id) matches.push_back(i);
    } else if (const auto* semantic = std::get_if<SemanticTarget>(&target)) {
        for (const auto& entry : snapshot.semantics.nodes)
            if (entry.node.index < included.size() && included[entry.node.index] && entry.role == semantic->role &&
                entry.name == semantic->name)
                matches.push_back(entry.node.index);
    } else if (const auto* path = std::get_if<PathTarget>(&target)) {
        if (!elements.empty()) {
            std::uint32_t current = scope ? scope->index : 0;
            for (std::size_t i = 0; i < path->children.size(); ++i) {
                const auto& children = elements[current].children;
                if (path->children[i] >= children.size()) {
                    check.error("target_not_found", "/target/children/" + std::to_string(i),
                                "The element has " + std::to_string(children.size()) + " children.");
                    return {std::nullopt, std::move(errors)};
                }
                current = children[path->children[i]];
            }
            matches.push_back(current);
        }
    } else {
        const auto position = std::get<PointTarget>(target).position;
        check.point(position, "/target/position");
        if (!errors.empty()) return {std::nullopt, std::move(errors)};
        // Topmost painted first: the reverse of the z_index paint order over the observed hierarchy.
        const auto layer = [](const InspectionElement& element) {
            return std::any_of(element.properties.begin(), element.properties.end(), [](const auto& property) {
                const auto* flag = property.value ? std::get_if<bool>(&*property.value) : nullptr;
                return ((property.name == property_names::popup_anchor ||
                         property.name == property_names::drag_preview_x) &&
                        property.authored) ||
                       ((property.name == property_names::modal || property.name == property_names::portal) && flag &&
                        *flag);
            });
        };
        const auto marked = [](const InspectionElement& element, std::string_view name) {
            return std::any_of(element.properties.begin(), element.properties.end(), [&](const auto& property) {
                const auto* flag = property.value ? std::get_if<bool>(&*property.value) : nullptr;
                return property.name == name && flag && *flag;
            });
        };
        // Layers, and the detail::layer_key of each element's nearest one, by which layers stack.
        std::vector<bool> layers(elements.size());
        std::vector<std::uint32_t> levels(elements.size());
        std::uint32_t modals = 0;
        for (std::size_t i = 0; i < elements.size(); ++i) {
            layers[i] = layer(elements[i]);
            const auto above = elements[i].parent;
            levels[i] = above != no_inspection_parent && above < i ? levels[above] : 0;
            if (layers[i])
                levels[i] = detail::layer_key(marked(elements[i], property_names::modal),
                                              marked(elements[i], property_names::floating), levels[i], modals);
        }
        // Stacking follows presentation: a layer below the root is presented as a child of the root.
        const auto parent = [&](std::uint32_t i) {
            if (elements[i].parent == no_inspection_parent) return detail::no_order_parent;
            return layers[i] ? 0u : elements[i].parent;
        };
        const auto order = detail::stacking_order(elements.size(), parent, [&](std::uint32_t i) {
            const auto at = parent(i);
            return detail::stacking_key(at != detail::no_order_parent && elements[at].parent == no_inspection_parent,
                                        layers[i], elements[i].style.z_index, static_cast<std::int32_t>(levels[i]));
        });
        for (auto it = order.rbegin(); it != order.rend(); ++it) {
            const auto i = *it;
            if (!included[i]) continue;
            const auto& geometry = elements[i].geometry;
            if (geometry && geometry->visible && inside(geometry->border_box, position) &&
                (!geometry->clip || inside(*geometry->clip, position))) {
                matches.push_back(static_cast<std::uint32_t>(i));
                break;
            }
        }
    }
    if (matches.empty()) {
        check.error("target_not_found", "/target", "No element in this snapshot matches the target.");
        return {std::nullopt, std::move(errors)};
    }
    if (matches.size() > 1) {
        check.error("ambiguous_target", "/target",
                    std::to_string(matches.size()) + " elements match (" + node_list(matches) +
                        "); use an author ID or a more specific target.");
        return {std::nullopt, std::move(errors)};
    }
    return {NodeHandle{snapshot.generation, matches.front()}, {}};
}

} // namespace kumihimo
