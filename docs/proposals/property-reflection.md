# Property reflection

> Partly implemented: a host property schema, its per-generation observations and Inspector rows generated from both are described under [host property reflection](../architecture/ui-model.md#implemented-host-property-reflection). Node property reflection, derived values and the candidates below are still proposed. Active scope is in [current work](../roadmap/current.md).

## Proposed property reflection

Extend the implemented descriptors as the schema evolves, without a general reflection framework or editor SDK dependency. Add valid range/enum metadata when a numeric or enumerated property is introduced, and distinguish derived or read-only values if they are exposed. A property can affect multiple stages; do not force style/layout/paint/semantics into a mutually exclusive enum.

Use the same descriptors for Inspector generation and invalidation. Do not maintain a second editor-owned list of types/defaults. This proposal does not add fields to JSON v1. Path-finder consumes this metadata under its [bridge contract](../integrations/path-finder.md).

Separate static schema descriptors from observations of one generation. The schema supplies stable property ID, display name, semantic type, default/absence rules, editability, validation rules, enum/range metadata where applicable, and affected stages. Observations join current, authored, default, inherited, and resolved values as applicable, source origin, component owner, and generation. Missing or inapplicable values are explicit rather than guessed from a rendered result; derived observations are read-only unless they expose a declared edit operation.

The affected-stage set follows [property effects](../architecture/styling.md#property-effects); resource-related effects need an explicit extension when resource properties are introduced. Metadata can support semantic, style, layout, paint, resource, and interaction work without requiring incremental evaluation. Inspector edits validate a typed candidate, enter the ordinary command/transaction or declared runtime edit boundary, and publish one accepted generation. A generic Inspector must discover editors from this schema without hardcoding Box/Text properties, and observe the resulting property/source metadata after an edit.

Host property reflection now covers the host side of this split: a validated `PropertySchema` of IDs, captions, editors, ranges, choices, reset values and commands, separate `PropertyObservations` per generation, and `PropertyFields` composing the Inspector from both. Remaining candidates:

- Document node properties: display names, editability and range/enum metadata on [node property descriptors](../architecture/ui-model.md#implemented-property-metadata), and a generic node Inspector discovering editors from them for Path-finder.
- Read-only and derived properties, and observations that join authored, default, inherited and resolved values with source origin and owner.
- Mixed values when several selected objects are edited together, and per-property reset or override indicators.
- Schema and observation records in inspection, snapshot bundles and the [capability manifest](agent-capability-manifest.md), so an agent can discover a property and its editor without reading the tree.
- Typed edit requests that validate a candidate value against the schema before a command runs, instead of each host parsing its editor's requests.

## Promotion criteria

Promote only the schema/observation fields needed to discover and edit a property in the active Inspector fixture. New property kinds, range/enum fields and derived-value editing need their own consumer requirement.
