# Agent capability manifest

> Partly implemented: one generation's operation inventory, commands with their state and schemas, permitted object IDs and semantic targets, saved as `kumihimo-capabilities` JSON v1, are described under the [capability manifest](../architecture/inspection.md#implemented-capability-manifest). A reader, a transport, production build switches and the operations the first adapter does not offer are still proposed. Active scope is in [current work](../roadmap/current.md).

## Proposed agent capability manifest

Agents operate UI through meaning rather than screen scraping. The [implemented manifest](../architecture/inspection.md#implemented-capability-manifest) projects one generation's commands, semantic targets and an adapter's operation declarations; it is not an agent-specific runtime API. Still proposed:

- Adapters that offer the operations the first one leaves undeclared: property inspection, semantic actions, input replay, invariant queries, source-target editing and reload, each with its request/result schema, availability, permission/development restrictions and target/generation preconditions.
- A reader and a transport, with the manifest version independent of document, replay and bundle versions.
- Production builds that keep development-only commands and private state out of their manifests.

Editing resolves validated source mappings through a host-authorized source adapter, and runtime property edits use declared commands or edit operations. Capability discovery grants no bypass of eligibility, transactions or lifetime checks.

## Exposure and permission

- A command being enabled, or a semantic action being available, does not authorize a caller. The host declares per adapter which commands, entries and values are exposed and which requests need a person's confirmation, and checks each request against that before the ordinary eligibility and argument validation.
- Sensitive values, such as password fields and private application state, are left out unless the host exposes them.
- The exposure for agents is separate from the one for [operating system accessibility](../architecture/semantics.md#accessibility-and-automation-boundary).
- Every external schema carries its own version, and a refused request is reported apart from a disabled one.

## Promotion criteria

Promote discovery only when a concrete adapter cannot use its declared inspect/invoke/capture interfaces without a machine-readable operation inventory. Include only those operations, with explicit permissions and unsupported results.
