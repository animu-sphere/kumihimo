# Current

## v0.11.0 candidate: Game UI

Make the menus and HUD of a game practical on the same runtime as desktop UI, and let what they need improve navigation, overlays, time and update cost for every consumer. The [game UI consumer design](../integrations/game-ui.md) owns the scenarios, the ownership split and the adoption rules; this page names only outcomes. Each slice is its own pull request.

The reference application is [`examples/game-ui`](../integrations/game-ui.md#reference-application), with simulated game state, explicit time and scripted gamepad input.

### Gameplay HUD

- **Cost.** Remove the work that the [measured baseline](../integrations/game-ui.md#frame-cost) shows and no player sees: checking every drop target of the pack for each presentation, and presenting an idle HUD again. Optimize only what it shows.

### Exit criteria

- The screens written in both authoring paths present alike.
- An idle HUD presents nothing new, and opening a menu costs the same whatever the pack holds. The UI's share of a frame stays the game's decision.

The remaining scenarios are [game UI candidates](backlog.md#game-ui) in the [backlog](backlog.md).

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
