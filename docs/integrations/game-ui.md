# Game UI

> Consumer design. The Proposed sections describe a workload, not support; no game has shipped on Kumihimo and no game screen has been measured. [Current work](../roadmap/current.md) owns the selected scenarios, the [backlog](../roadmap/backlog.md#game-ui) the others and the [support matrix](../reference/support-matrix.md) the evidence.

A game is another consumer of the one runtime, beside desktop, DCC, editor and agent UI. Its menus, HUD and inventory use the same documents, layout, input, semantics, paint and Replay, in C++ or `.kumihimo`. There is no game runtime, and a need found here becomes a general capability only when composition cannot meet it.

## Proposed ownership

| Owner | Owns |
| --- | --- |
| Game (host) | Game loop, game state and rules, clocks and pausing, input devices with their dead zones and repeat, camera and projection, GPU device, queues and render graph, and whether a screen may open |
| Kumihimo | The UI's projection of that state, layout, focus and navigation, normalized input, commands, UI time evaluation, draw data and observation |
| Optional Game UI Kit | Reusable compositions such as a health bar or an item slot, with no layout engine, input dispatcher, renderer or state store of their own |

HP, items and quests stay in the game or the kit, never in core. The UI requests a change through a [command](../architecture/commands.md), and the game accepts or rejects it, whether a person, a test or an agent asked. An agent gets no route into game state or GPU resources beyond those commands and the [semantic tree](../architecture/semantics.md).

## What games can already use

Try these before adding anything:

| Need | Existing means |
| --- | --- |
| Gamepad | Host-normalized `Navigate`, `Activate` and `Cancel` with [geometric movement and focus recovery](../architecture/input.md#implemented-prototype-focus-dispatch), and [gamepad shortcuts](../architecture/commands.md#implemented-gamepad-shortcut-boundary); the [Win32 host](../architecture/input.md#host-boundary) shows dead zones and repeat |
| Confirmations and pause menus | A [Modal or Dialog](../guides/modal-dialog.md#on-the-runtime-facade) that takes focus, closes on Cancel and returns focus to its opener; a confirmation [stacks](../guides/modal-dialog.md#stack-a-confirmation) above the menu that asks it |
| Placement against screen edges | [Stack alignment](../architecture/layout.md#implemented-stack-placement), [absolute offsets](../architecture/layout.md#implemented-absolute-positioning) and [percentages](../architecture/layout.md#implemented-percentage-sizing) |
| Aspect ratios | [Width layouts](../architecture/layout.md#implemented-width-layouts) |
| Safe area | The host's insets as the root's padding, such as an `edges` [theme token](../architecture/styling.md#implemented-theme-variable-boundary) a style reads |
| Reference resolution | The host chooses the logical viewport and the device scale together |
| Linear and circular gauges | [ProgressBar](../guides/progress-bar.md); a [conic gradient](../architecture/rendering.md#implemented-conic-gradients) with a hard stop on a round box |
| Easing and reduced motion | [Transitions](../architecture/styling.md#implemented-property-transitions), [fades](../architecture/styling.md#implemented-enter-and-exit-animation), [parameter tracks](../architecture/rendering.md#implemented-procedural-parameter-animation) and the [motion preference](../architecture/styling.md#implemented-motion-preference) on host time |
| Materials | [Slang fills](../architecture/rendering.md#implemented-procedural-fills) and [custom shapes](../architecture/rendering.md#implemented-custom-shapes) with typed parameters and a declared fallback |
| 3D previews and maps | [External textures](../guides/external-texture.md) with their overlay and coordinate mapping |
| Button glyphs | A host value that names the last device used, read by the view |
| Split screen | One `Runtime` per player, each with its own viewport, focus and input |

These are building blocks with evidence of their own. Combining them into a game screen is what the scenarios check.

## Reference application

[`examples/game-ui`](../../examples/game-ui/main.cpp) is a window-free host with simulated game state, explicit time and scripted input: a world that keeps its own state and clock, stops while a menu runs and takes the input the UI leaves. It is not a game or an engine, and it grows [scenario by scenario](#proposed-scenarios).

It has the title, settings and pause screens and a HUD: health, the objective and notices along the top, and two skills with their cooldowns at the bottom right. The HUD is Boxes and Text over plain states and lists of records, which the game projects from its world each frame it runs; the host gives the safe area as the `safe_area` theme token. The game owns which are open; the settings, the pause menu and the question to quit are [Dialogs](../guides/modal-dialog.md#on-the-runtime-facade) composed only while open, which fade and stack. The settings edit a draft that only Apply gives to the game, and reduced motion reaches the runtime. The menus and the HUD each have a [runtime of their own](#time), painted one above the other. The look is a [theme and a few styles](../../examples/game-ui/game-ui.style.kumihimo) over the widgets' own. Both are written twice, as views ([menus](../../examples/game-ui/game-ui.kumihimo), [HUD](../../examples/game-ui/hud.kumihimo)) and in C++, over the same states and commands.

```powershell
cmake --build build --config Release --target kumihimo_game_ui
& .\build\Release\kumihimo_game_ui.exe
& .\build\Release\kumihimo_game_ui.exe --snapshot confirm build\game-ui\confirm
```

Without arguments it plays the scenario by gamepad presses at 4:3, 16:9 and 21:9, and fails unless focus is on the expected control after every press, the world holds still while the menus move, no press meant for a menu reaches the world, and the recording plays back to the same frames. It plays both forms and fails unless they give equal frames and semantics after every step, fades included. It then pauses in the middle of the HUD's motion: the HUD keeps one frame while the pause menu fades in above it, goes on from there on resuming, and both recordings play back to the same frames. It checks the HUD at the same aspect ratios, with title-safe margins and with a notch and a home bar, and with a long and a Japanese objective: every element stands inside the safe area, no part covers another, and at device scales 1, 1.5 and 2 the panels paint exactly where the pointer hits them. `--snapshot` writes the `title`, `settings`, `hud`, `pause` or `confirm` screen as a [snapshot bundle](../guides/inspector-hierarchy.md#snapshot-bundles), of the HUD's runtime for `hud` and of the menus' for the others.

## Proposed scenarios

| Scenario | What it exercises |
| --- | --- |
| Title, settings and pause | Every required operation by gamepad alone, a confirmation above the pause menu, focus returning on Back, UI motion while the game is paused |
| Gameplay HUD | Values changing every frame, gauges and cooldowns, screen edges at several aspect ratios and safe areas, input passing to the world, measured cost |
| Inventory and equipment | Stable item identity, a virtual grid, selection, drags by pointer and gamepad, rejected and cancelled moves |
| Character preview and minimap | External textures with overlays, coordinate mapping, resize and synchronization |
| Skill tree and radial menu | Free placement, pan and zoom, directional movement, input on shapes that are not rectangles |
| Dialogue and results | Text revealed over time, skipping, long translations, Replay |

### Screens and focus

The game owns which screen is open; the UI presents it from state and requests changes by command. Core gains no screen router. What the menus showed:

- Geometric movement reaches every control of these screens, so they need neither wrapping nor [explicit neighbors](../architecture/input.md#proposed-directional-navigation).
- A [RadioGroup](../guides/radio-group.md) takes Up and Down for its own options and wraps, so a gamepad without a Tab-like button cannot leave it by direction. Until that changes, offer a choice in a gamepad menu through another control, such as a Slider.

### HUD composition

What the first HUD showed:

- Ordinary flex layout keeps the parts apart at every aspect ratio without anchors: a row of vitals, objective and notices, and a row of skills. The objective needs `shrink: 1` to wrap between its neighbors.
- A round cooldown is a [conic gradient](../architecture/rendering.md#implemented-conic-gradients) with a hard stop at the share that is left, clipped to a round Box. A view's gradient [reads the share](../architecture/ui-model.md#implemented-kumihimo-views) from the skill's record.
- A gauge is two Boxes that `grow` by the value and by what is missing, clipped to the [rounded background](../architecture/rendering.md#implemented-shape-clipping) of the track around them. It has no gauge role, so a Text beside it states the value.
- A view cannot write a [ProgressBar](../guides/progress-bar.md) or a [Toast](../guides/toast.md), whose roles say what a gauge and a notice are, so this HUD does without; the [backlog](../roadmap/backlog.md#kumihimo-language-candidates) has the candidate.

### Input shared with the world

One physical press reaches either the UI or the world. The host offers input to the UI first and gives the world what is left. `RuntimeUpdate::consumed` covers controls that hold input, such as a text field or a drag, and an open Modal's background takes none; whether a press landed on a HUD panel is a hit test on the accepted presentation today. The HUD scenario decides whether the runtime should report that itself.

### Time

The game supplies time, and pausing the game must not freeze the menu that paused it. The reference application gives each clock [a runtime](../proposals/animation.md#time-domains) and needs nothing new from core: it advances the HUD's only while the world runs, so health that is still easing and a notice that is still fading stop where they are, and appends the menus' draw list to the HUD's. What it showed:

- Advance the HUD, then give it the world's new values, so what they start begins at the current time.
- A runtime's time does not go back, so the HUD counts its own time instead of reading a world clock that restarts with each game.
- A recording starts from settled motion, so finish what a resize or a theme change started before `record()`.
- The window's size, the theme and the motion preference go to both runtimes. Semantics, recordings and snapshot bundles stay per runtime, so no bundle shows the pause menu over the HUD, and the HUD's semantic tree does not say that a menu covers it.

### Frame cost

The whole frame is about 16.7 ms at 60 frames per second and 8.3 ms at 120, and the UI gets only a part that the game decides. Measure an idle HUD, a HUD whose values change every frame, opening a screen, and later a large collection, with median, p95 and p99 as well as the first frame, separately from the budget. An optimization follows a measured cost, matches the full-tree reference and belongs to the [performance candidates](../roadmap/backlog.md#performance).

### World-space views

A UI in the world is an ordinary UI drawn into a target the host places. The host projects anchors, distance, occlusion and off-screen direction into plain values, and turns a ray hit into a logical position. Tracking, both-eye rendering and depth composition stay with the host or an adapter, and core takes no world coordinates.

## Proposed adoption rules

- A capability enters core when a scenario fails without it and more than one kind of consumer can use it. Until then it is a composition in the reference application, and later perhaps in the kit.
- Each scenario runs from recorded input and time. External images are outside [Replay](../guides/external-texture.md#limits), and the check says so.
- A feature that both authoring paths offer gives equal semantics, layout and paint in both.
- Checks cover several viewports, scales and aspect ratios, long and Japanese text, and reduced motion.
- A physical controller, GPU, operating system or engine that was not tried is not described as supported.

## Open questions

Whether the Vulkan menu presents the reference application's view on screen, and which compositions are used often enough to become the kit.
