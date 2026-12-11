#pragma once

#include <kumihimo/style/shader_parameters.hpp>
#include <kumihimo/ui/property_reflection.hpp>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// Editors for a shader's declared parameters, generated from its reflected manifest and editor metadata through
// property reflection, so a shader tool edits them with the ordinary Inspector widgets.
namespace kumihimo::authoring {

// Where the generated editors live: property IDs are <id>-<parameter name> and base commands
// <command>.<parameter name>.
struct ShaderParameterSchemaOptions {
    std::string id;
    std::string command;
    // The first of the nonzero text-edit owner IDs of the shown drafts: one per edited number or component, in
    // declaration order. The host keeps the range for this editor.
    std::uint64_t owner = 1;
};

// A declaration's parameters as a property schema. Numbers edit as a number within the editor range, or without
// one within finite float bounds; points as a vector of x and y; colors as a vector of linear-light r, g, b and
// straight a in [0, 1]. Each takes its editor default as its reset value, its label as its caption (its name
// otherwise) and its description as its hint. Parameters of a group form a section keyed and labelled by the group,
// and ungrouped parameters then join the "General" section. Textures are selected by the host, not edited: they get
// no editor and are listed as unsupported.
struct ShaderParameterSchema {
    ShaderParameters declaration;
    ShaderParameterSchemaOptions options;
    PropertySchema schema;
    std::vector<std::string> unsupported; // Declared names without an editor, in declaration order.
};
Result<ShaderParameterSchema> shader_parameter_schema(const ShaderParameters&, ShaderParameterSchemaOptions);

// Pending number texts by the action that edits them: <command>.<name> for a number and <command>.<name>.<key> for
// a point or color component.
using ShaderParameterDrafts = std::map<std::string, TextEditState, std::less<>>;
// The observations of a request's named values: a number or component shows its draft, or the canonical text of its
// value under its owner ID when it has none. Every edited parameter needs a value of its kind (shader_parameter_value at
// /values/<name>); drafts for other actions are rejected (shader_parameter_draft at /drafts/<action>).
Result<PropertyObservations> shader_parameter_observations(const ShaderParameterSchema&, const NamedShaderParameters&,
                                                           const ShaderParameterDrafts& = {});

// The values after an action's draft is committed: the text is parsed with the property's range and replaces that
// number or component. An action that edits no parameter (shader_parameter_action) or a draft that does not parse
// is rejected, and the caller keeps its values.
Result<NamedShaderParameters> commit_shader_parameter(const ShaderParameterSchema&, NamedShaderParameters,
                                                      std::string_view action, std::string_view draft);

// A Column <id> holding the generated rows in a PropertyGrid <id>-grid, then one <id>-<name>-unsupported Text per
// unsupported parameter saying that the host supplies it. The fields take `props` as PropertyFields does.
Result<Element> ShaderParameterEditor(const ShaderParameterSchema&, const PropertyObservations&,
                                      PropertyFieldsProps = {});

} // namespace kumihimo::authoring
