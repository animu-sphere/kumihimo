# Current

## v0.11.0 candidate: Game UI

Make the menus and HUD of a game practical on the same runtime as desktop UI, and let what they need improve navigation, overlays, time and update cost for every consumer. The [game UI consumer design](../integrations/game-ui.md) owns the scenarios, the ownership split and the adoption rules; this page names only outcomes. Each slice is its own pull request.

The reference application is [`examples/game-ui`](../integrations/game-ui.md#reference-application), with simulated game state, explicit time and scripted gamepad input.

### Gameplay HUD

- **Input for the world.** The host learns which presses the UI took.
- **Cost.** An idle HUD and one whose values change every frame join the [benchmark suite](../guides/development.md#performance-benchmark-suite). Optimize only what they show.

### Exit criteria

- No scripted press acts on both the UI and the world.
- The screens written in both authoring paths present alike.
- The HUD workloads have a recorded baseline with median, p95 and p99 per stage. The UI's share of a frame stays the game's decision.

The remaining scenarios are [game UI candidates](backlog.md#game-ui) in the [backlog](backlog.md).

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
