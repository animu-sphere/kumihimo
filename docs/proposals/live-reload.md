# Live reload transactions

> Proposed design. The [Win32 Vulkan menu](../architecture/rendering.md#implemented-menu-view-reload) implements an atomic reload of its `.kumihimo` view and a [shader hot reload](../architecture/rendering.md#implemented-shader-hot-reload) that checks the view against each reloaded manifest for its own host state, and the runtime facade [reloads a mounted `.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views) explicitly; the general transaction below is not implemented. It covers UI sources, including the proposed [`.kumihimo` language](kumihimo-language.md), and Slang shaders. Active scope is in [current work](../roadmap/current.md).

## Live reload transaction

Proposed sequence:

```text
file watcher / manual reload / Path-finder
  → change set + revision
  → resolve dependencies
  → parse / compile / validate
  → stage candidate IR + resources
  → check state compatibility
  → prepare a coherent runtime snapshot
  → commit at the host update boundary
  → retire the old generation safely
```

1. Parse and validate the edited source using the runtime schema, preserving source origins.
2. Lower components and resolve required references into a candidate using ordinary runtime boundaries.
3. Analyze identity/type/state-schema compatibility and prepare declared state preservation or migration.
4. Settle the candidate and calculate full-tree style/layout/semantics/paint, including focus/interaction recovery, before acceptance.
5. Atomically publish one coherent generation at the host update boundary, then render and expose inspection, invariant evaluation, and capture for that generation.

A rejected candidate leaves the last valid tree usable; a failure at any step keeps the last known good UI and returns diagnostics, and the current UI is never discarded first. Parsing and shader compilation may run in the background, but reactive state and publication stay on the existing UI thread and host boundary. Successful reload cleans up removed bindings/components and preserves only state declared compatible by identity, node/component type, and state schema. Author IDs and reconciliation keys must have explicit scopes before this can be reliable.

Application state remains host-owned throughout reload. GPU resources replaced by a document follow completion-safe retirement; see [rendering](../architecture/rendering.md). Initial atomic full-document reload can precede fine-grained patches.

Compatible reload preserves declared keyed component identity/owner and local state, focus, compatible scroll offsets or anchors, selection by stable logical/semantic identity, accepted async values when resource identity is unchanged, and command ownership where valid. Generation-bound handles and action targets must be resolved again against the accepted generation. Compatibility must be checked under each owning subsystem's rules; matching an author ID alone is insufficient. Type/state-schema changes, removed nodes, or incompatible bindings require declared subtree recreation, reset/cleanup, and recovery rather than forced preservation. Migration failure rejects the candidate.

Invalid parse, validation, lowering, or presentation candidates leave the previous valid generation visible and usable, with source-located diagnostics. Preparation must not dispose retained owners or deliver candidate effects before acceptance; rejected staging work is discarded and its resources cleaned up safely. Atomic publication is a UI-generation guarantee, not rollback of unrelated host application data. Reload reuses the ordinary generation/publication model rather than creating an editor-specific runtime. Tooling may request a snapshot after that generation renders and measure edit-to-verified-snapshot latency under [inspection](../architecture/inspection.md#proposed-diagnostics-and-comparisons).

## Reload control

- An explicit reload of a mounted [`.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views), used by the first app and the Settings starter, accepts or rejects a whole edited view and keeps state, focus and scroll. The Settings starter's [view watch](../guides/settings-starter.md#reload-an-edited-view) polls the view's files and their imports in its host and reloads once a save settles. A shared watching adapter and bundler hot module replacement, such as Vite's on the [Web host](web-host.md), follow.
- The file watcher and HMR live in host adapters or an optional module, never in core. A watcher debounces temporary files, renames and bursts of events on save.
- Content hashes and a dependency graph identify what changed; a change to an import or a shader include propagates to its dependents.
- Each asynchronous candidate carries a revision and the generation it was based on. A stale compile result is discarded and, when needed, prepared again from the latest state.
- Interdependent UI, shader and metadata changes form one compatibility unit.
- The tree is never replaced during input dispatch or drawing; the switch happens at a declared update boundary.
- Rebuilding the whole candidate establishes correctness first; differential reload follows measurement.
- A change to a style file alone keeps the existing tree and resolves styles again, with layout recomputed where sizes change. Its result equals a full reload's.

## State preservation

Identity rests on the component owner path, stable IDs or keys, and compatible type and state schema, not on display names or child positions. Incompatible state is never migrated by force.

| State | Proposed behavior |
| --- | --- |
| Host application state and undo history | Unchanged by a UI reload |
| Local and reactive state | Kept when owner, key and type are compatible; otherwise that range is reset or the candidate rejected |
| Text input | Keeps the host's accepted value and an uncommitted edit apart, and keeps both when compatible |
| Focus and selection | Restored to the same valid semantic target; a declared fallback when it is gone |
| Scroll and tree expansion | Restored by stable ID and clamped to the new extent |
| IME composition, drags and pointer capture | Cancelled explicitly when safe continuation cannot be guaranteed |
| Animation | The clock continues; a compatible track keeps its phase, an incompatible one restarts by declared rules |
| GPU resources | Compatible resources are reused; unneeded generations are freed after completion |

A removed owner's cleanup runs once. A rejected candidate changes no existing state. Migration rules and their results are observable through inspection and diagnostics.

## Shader reload

```text
.slang / include / parameter metadata changed
  → Slang compile → reflection → validate material bindings
  → create candidate pipeline → publish → retire old pipeline
```

- Check parameter names and types, resource bindings, entry points and the paint contract for compatibility.
- Compatible values are kept and new parameters take their validated defaults. When a removal or type change invalidates an existing binding, accept it only together with the matching UI change, or reject the candidate.
- Pipeline creation follows the backend's threading contract.
- Old shaders, pipelines, descriptors and textures retire on GPU completion.
- A compile or pipeline failure keeps the last good paint.
- Compiled artifacts are cached under the [shader ownership policy](look.md#shader-ownership-and-execution-policy).

The menu's [shader hot reload](../architecture/rendering.md#implemented-shader-hot-reload) already rebuilds artifacts, prepares their pipelines beside its frames and replaces registrations under these rules for one host; a reusable host API for it is [current work](../roadmap/current.md), and one transaction for shaders and views is in the [backlog](../roadmap/backlog.md#authoring-and-tooling).

## Development connection

Path-finder and agents send revisioned patches to a running host, which reloads them and returns acceptance or rejection with diagnostics; inspection and snapshots then observe the accepted generation. The connection is enabled explicitly, for development only: initially local, authenticated and permission-limited, restricted to allowed asset roots and bounded in size. It allows no arbitrary code execution or file access, and sensitive values such as passwords never reach inspection, replay or snapshots. A conflicting edit is rejected against its base revision or resolved explicitly. An agent reaches it through the [agent API](agent-api.md#verified-edits) and its permissions and transports; the rest of transport and protocol versioning stays open under the [Path-finder bridge](../integrations/path-finder.md#proposed-editor-bridge).

## Replay

An accepted reload is recorded as an ordinary generation update, as [replay](../architecture/replay.md) already does for its reload steps:

- the update boundary, old and new revisions, content hashes and references to the IR and shader artifacts;
- the state-migration rules and their observed results, the clock, resource readiness and command generation;
- where useful, rejected candidates and their diagnostics.

Native and Web playback compare semantic, layout and paint observations first and GPU images under conditional tolerances. Playback depends on neither live file watching nor real compile timing: recorded artifacts apply at their recorded boundaries, and host commands' external side effects do not run again. A hash alone cannot reproduce an edit, so the needed sources, artifacts and environment are kept. CPU and GPU results compare under the existing numeric and image tolerances.

## Verification

- Reload: style changes, added and removed elements, preserved input, focus and scroll, incompatible state, rejected candidates, repeated saves and discarded stale asynchronous results.
- Shader: parameter changes, compile failures, reflection mismatches, replacement while the GPU is busy and resource retirement.
- Replay: reapplying accepted revisions without external side effects and with equal observations.
- Lifetime: once-only cleanup, leaks, stale handles, discarded candidates and thread boundaries.
- Security: unauthorized connections and patches are rejected.
- Performance: save-to-acceptance time, update-thread stall, peak memory, rebuilt node count and pipeline creations join the existing benchmarks with p50/p95 and recorded conditions.

## Promotion criteria

Promote only the reload behavior required by a source-edit fixture: atomic acceptance/rejection and the exact state/selection compatibility it exercises. General migration schemas, arbitrary patching and broader resource preservation require separate fixtures.

## Non-goals

Hot-patching C++ binaries or replacing arbitrary DLLs is a separate problem. Reload does not promise to keep every state across every structural change. File watching, the development connection and the runtime compiler can be left out of product builds.
