# Current

## v0.11.0 candidate: Game UI

Make the menus and HUD of a game practical on the same runtime as desktop UI, and let what they need improve navigation, overlays, time and update cost for every consumer. The [game UI consumer design](../integrations/game-ui.md) owns the scenarios, the ownership split and the adoption rules; this page names only outcomes. Each slice is its own pull request.

The reference application is [`examples/game-ui`](../integrations/game-ui.md#reference-application), with simulated game state, explicit time and scripted gamepad input.

### Title, settings and pause

- **Menus in `.kumihimo`.** A view writes a Dialog and its close command, and the screens of this scenario are written in it as well as in C++.

### Gameplay HUD

- **Composition.** Health, cooldowns, an objective and notifications at the screen's edges, from existing primitives first. The host supplies the safe area.
- **Two clocks.** The HUD stops with the game while the pause menu keeps moving, by one of the [time domain](../proposals/animation.md#time-domains) options.
- **Input for the world.** The host learns which presses the UI took.
- **Cost.** An idle HUD and one whose values change every frame join the [benchmark suite](../guides/development.md#performance-benchmark-suite). Optimize only what they show.

### Exit criteria

- While the game is paused, HUD motion holds still and menu motion continues. The recorded session with the HUD replays to the same frames.
- No scripted press acts on both the UI and the world.
- The HUD keeps its elements inside the safe area, and paint agrees with hit testing, at 4:3, 16:9 and 21:9 and at several device scales.
- The screens written in both authoring paths present alike.
- The HUD workloads have a recorded baseline with median, p95 and p99 per stage. The UI's share of a frame stays the game's decision.

The remaining scenarios are [game UI candidates](backlog.md#game-ui) in the [backlog](backlog.md).

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
