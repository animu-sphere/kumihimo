# Snapshot bundles and CLI

> Partly implemented: bundle v1 capture, loading and verification, comparison, the PNG encoder and decoder, and `kumihimo_snapshot capture`, `verify` and `diff` are described under [snapshot bundle tooling](../architecture/inspection.md#implemented-snapshot-bundle-tooling). The remaining artifacts below, perceptual and GPU-tolerance comparison and performance counter comparison are still proposed. Active scope is in [current work](../roadmap/current.md).

## Proposed runner and snapshot bundle

Bundle v1, its capture, verification and comparison, and the [offscreen runner](../architecture/inspection.md#implemented-prototype-offscreen-runner) are owned by [snapshot bundle tooling](../architecture/inspection.md#implemented-snapshot-bundle-tooling). A snapshot observes one settled generation, while [Replay](../architecture/replay.md) describes progression between generations; capture keeps CPU observations and completed readback from the same generation, and missing artifacts carry an explicit reason.

Candidate artifacts beyond bundle v1:

| Artifact | Content and owner |
| --- | --- |
| State | Host-declared reproducible input state, excluding private or sensitive slots |
| Invariants | Owned declarations, actual observations, outcomes and located diagnostics from the same generation |
| Sources | Owned source map and property/component provenance with explicit unavailable origins |
| Metrics | Allocation/memory and render counters when available, plus optional CPU/GPU timing with measurement conditions |

Candidate operations beyond `capture`, `verify` and `diff`: perceptual and GPU-tolerance comparison, performance counter comparison, and font-profile or GPU capture through the CLI. GPU capture requires a declared device and format, and Vulkan output is compared with the same scene under declared device/format tolerances; unavailable requested backends are diagnosed under the runner boundary. Executable names, switches and artifact filenames for these are not committed.

## Promotion criteria

Promote a bundle format or CLI only when a consumer must persist or exchange a reproducible capture beyond the in-process runner. Bound the required artifacts and validate unsupported versions/missing data without scheduling a transport stack.
