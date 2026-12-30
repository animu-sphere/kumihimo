# Game UI

> Consumer design. The Proposed sections describe a workload, not support, and [the measured cost](#frame-cost) is that of the reference application. One small game, the solitaire [Kumi Klondike](https://github.com/snkmcb/kumi-klondike), has been released on Kumihimo; its [integration notes](https://github.com/snkmcb/kumi-klondike/blob/main/docs/integration.md) record how it draws its HUD and what it found. The [backlog](../roadmap/backlog.md#game-ui) owns the scenarios still to build and the [support matrix](../reference/support-matrix.md) the evidence.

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

[`examples/game-ui`](../../examples/game-ui/main.cpp) is a host with simulated game state, explicit time and scripted input: a world that keeps its own state and clock, stops while a menu runs and takes the input the UI leaves. It is not a game or an engine, and it grows [scenario by scenario](#proposed-scenarios).

It has the title, settings and pause screens, a pack of items and a HUD: health, the objective and notices along the top, and two skills with their cooldowns at the bottom right. The HUD is ordinary widgets, Boxes and Text over plain states and lists of records, which the game projects from its world each frame it runs; the host gives the safe area as the `safe_area` theme token. The game owns which are open; the settings, the pause menu and the question to quit are [Dialogs](../guides/modal-dialog.md#on-the-runtime-facade) composed only while open, which fade and stack. The settings edit a draft that only Apply gives to the game, and reduced motion reaches the runtime. The menus and the HUD each have a [runtime of their own](#time), painted one above the other. The look is a [theme and a few styles](../../examples/game-ui/ui/game-ui.style.kumihimo) over the widgets' own. Both are written twice, as views ([menus](../../examples/game-ui/ui/game-ui.kumihimo), [HUD](../../examples/game-ui/ui/hud.kumihimo)) and in C++, over the same states and commands. [game.hpp](../../examples/game-ui/game/game.hpp) holds all of it. Two hosts use it: `kumihimo_game_ui`, which checks it without a window, and a [window](#in-a-window).

```powershell
cmake --build build --config Release --target kumihimo_game_ui
& .\build\Release\kumihimo_game_ui.exe
& .\build\Release\kumihimo_game_ui.exe --snapshot confirm build\game-ui\confirm
```

Without arguments it plays the scenario by gamepad presses at 4:3, 16:9 and 21:9, and fails unless focus is on the expected control after every press, the world holds still while the menus move, no press meant for a menu reaches the world, and the recording plays back to the same frames. It plays both forms and fails unless they give equal frames and semantics after every step, fades included. It then pauses in the middle of the HUD's motion: the HUD keeps one frame while the pause menu fades in above it, goes on from there on resuming, and both recordings play back to the same frames. It checks the HUD at the same aspect ratios, with title-safe margins and with a notch and a home bar, and with a long and a Japanese objective: every element stands inside the safe area, no part covers another, and at device scales 1, 1.5 and 2 the panels paint exactly where they keep a press from the world. The ring around each skill is lit exactly as far as its cooldown is over. Clicks and drags across the HUD, the pause menu and the world each act on one of them, also when the game pauses in the middle of a drag, and both recordings play back to the same frames. It moves and wears items in the pack by gamepad alone and by drags, at each aspect ratio and in both forms, and requires the pack unchanged after every refused or cancelled move. `--benchmark` runs the [frame workloads](../guides/development.md#performance-benchmark-suite). `--snapshot` writes the `title`, `settings`, `hud`, `pause`, `confirm` or `pack` screen as a [snapshot bundle](../guides/inspector-hierarchy.md#snapshot-bundles), of the HUD's runtime for `hud` and of the menus' for the others.

### In a window

`kumihimo_vulkan_game_ui` presents the same game in a [Win32 window](../../examples/game-ui/window/main.cpp) through the [Vulkan backend](../architecture/rendering.md#implemented-vulkan-primitive-boundary), with a plain background where a game would draw its world. The window follows its display's scale and any size, with the title-safe margins of the smaller screen. An XInput gamepad, the pointer and the keys play it: the arrow keys, Enter, Backspace and Escape stand for the directions, A, B and Menu. In the game, B dashes and Up throws a flare. It rests while minimized. Text is the placeholder shaper's fixed cells with glyphs from installed Windows fonts.

Its own [shader](../../examples/game-ui/ui/shaders/cooldown.slang) draws what is left of each skill's cooldown, with smooth edges and a marker where it ends. The HUD imports the shader and gives it each skill's share. The gradient it replaces is its declared fallback, which the window-free host paints. That host builds no shader, so it gives the declaration in C++. With `--hot-reload`, saving the shader [builds and replaces it](../architecture/rendering.md#implemented-shader-hot-reload) while the game runs or is paused; [development](../guides/development.md#win32-vulkan-game-ui) has the commands.

A [second shader](../../examples/game-ui/ui/shaders/interference.slang) is a [layer effect](../architecture/rendering.md#implemented-layer-effects) over the readout of health, its panel, label and bar together: bands of it slip sideways while health at 30 or less still falls. The game says which condition the readout is in, and a variant of the view's style gives the effect. At its lowest the readout is still, so an idle HUD draws no further frames. The window-free host paints it still throughout, and the bar shows the same health.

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
- A gamepad has no Tab, so its directions [leave a RadioGroup, a list, tabs or a toolbar](../architecture/input.md#leaving-a-group-by-direction) where the group has nothing further. The settings choose the difficulty in a vertical RadioGroup between other controls. Passing through it changes nothing, because a gamepad chooses with `Activate` only.

### HUD composition

What the first HUD showed:

- Ordinary flex layout keeps the parts apart at every aspect ratio without anchors: a row of vitals, objective and notices, and a row of skills. The objective needs `shrink: 1` to wrap between its neighbors.
- A round cooldown is a [conic gradient](../architecture/rendering.md#implemented-conic-gradients) with a hard stop at the share that is left, clipped to a round Box, or a [shader](#in-a-window) over the same Box with that gradient as its fallback. A view's gradient [reads the share](../architecture/ui-model.md#implemented-kumihimo-views) from the skill's record.
- A shade alone leaves a ready skill to be told by its text. A [gradient border](../architecture/rendering.md#implemented-gradient-borders) of the same share is a ring that lights up as the skill gets ready and is whole when it is, from the same value and without a shader.
- Health is a [ProgressBar](../guides/progress-bar.md#in-a-kumihimo-view) whose fill eases to each value, and a notice a [Notice](../guides/toast.md#place-a-notice-yourself) in the HUD's own column, so the semantic tree names the gauge, its value and each notice's urgency.

### Pack

The pack, opened from the pause menu, has 2,000 slots and three that are worn, each of which takes one kind of item. The [game's own rule](../../examples/game-ui/game/pack.hpp) says which moves fit and knows nothing of the UI. A lifts an item and A on another slot puts it there or exchanges the two; Cancel puts a lifted item back and returns focus to it, and closes the pack only when nothing is lifted. A pointer drags instead. What it showed:

- Slots are Buttons in a [VirtualGrid](../guides/virtual-list.md#virtualgrid), which composes only the ones near what shows. Geometric movement scrolls through it and crosses to the worn slots and back. A lifted item stays lifted while its slot is out of view, and a wheel scrolls the pack under a drag. A [typed drag](../architecture/input.md#implemented-typed-drag-and-drop) has one payload type per kind of item, and a check on its state clears a target that the game's rule refuses.
- One command moves items for the gamepad, a drag and a program, and refuses what the rule does not allow, so the screens cannot disagree about it.
- What a move makes of each slot is a word in the slot's record, which the view gives to `variant`, so the lifted item, the slots that take it and the one under it need no composition of their own.
- Slots keep their IDs while items move between them, so focus stays on its slot.
- A [Tooltip](../guides/popup-tooltip.md#explain-a-control) beside each item describes it, on gamepad focus and under a pointer alike, without a state for focus in the host. While an item is lifted the Tooltip shows what is in the slot it would go to.
- Many slots show the same label, so each has an [accessible name](../architecture/ui-model.md#implemented-c-form-authoring) of its own that says where it is, such as "Empty slot 12" and "Staff, slot 1", for assistive technology and for programs that find controls by name.
- A [DragPreview](../guides/drag-preview.md#in-a-kumihimo-view) beside the pointer names the item it drags. It follows the state the runtime stages the drag on and goes with it, after a drop, a refused drop or a cancellation.

The host still makes a record for every slot and lists every slot as a drop target whenever the pack changes, so its own work grows with the pack.

### Input shared with the world

One physical press reaches either the UI or the world. The host offers each input to the menus, then to the HUD, and gives the world what [neither claims](../architecture/input.md#sharing-input-with-a-world). What it showed:

- The boxes that place the HUD's panels cover the whole screen, so each lets the pointer through with `pointer_through`. A press between the panels reaches the world and one on a panel does not.
- A press decides for its whole drag. A camera drag goes on over a panel, and one that a pause interrupts still ends in the world, so nothing there stays held.
- The gamepad needs no rule of its own: nothing in the HUD takes focus, so its buttons are the world's until a menu opens.
- The press that closes the pause menu is the menu's, although the world runs again by the time the host looks.

### Time

The game supplies time, and pausing the game must not freeze the menu that paused it. The reference application gives each clock [a runtime](../proposals/animation.md#time-domains) and needs nothing new from core: it advances the HUD's only while the world runs, so health that is still easing and a notice that is still fading stop where they are, and appends the menus' draw list to the HUD's. What it showed:

- The C++ HUD declares `composes_from_state`, since its composition reads nothing of the world itself. Without that the runtime must compose it again for every projection.
- Advance the HUD, then give it the world's new values, so what they start begins at the current time.
- A runtime's time does not go back, so the HUD counts its own time instead of reading a world clock that restarts with each game.
- A recording starts from settled motion, so finish what a resize or a theme change started before `record()`.
- The window's size, the theme and the motion preference go to both runtimes. Semantics, recordings and snapshot bundles stay per runtime, so no bundle shows the pause menu over the HUD, and the HUD's semantic tree does not say that a menu covers it.

### Frame cost

The whole frame is about 16.7 ms at 60 frames per second and 8.3 ms at 120, and the UI gets only a part that the game decides. The [benchmark](../guides/development.md#performance-benchmark-suite) times an idle HUD, a HUD whose values change every frame, opening a screen, a large collection and the first frame, separately from the budget.

The baseline, from Release builds of 58267a5 with this benchmark on an AMD Ryzen 9 7950X under Windows (MSVC, placeholder text, 20 samples), as median / p95 / p99 of a frame. The stages come from a profiled run. Drawing is not included.

| Frames of | Whole frame | Document update | Style | Layout | Semantics | Paint | Allocations per frame |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `hud-idle` | 49 µs / 57 µs / 86 µs | 28 µs / 37 µs / 52 µs | 2.8 µs / 3.5 µs / 5.1 µs | 1.3 µs / 1.7 µs / 2.5 µs | 1.4 µs / 1.8 µs / 2.7 µs | 3.7 µs / 4.5 µs / 6.7 µs | 728 |
| `hud-active` | 134 µs / 233 µs / 324 µs | 83 µs / 101 µs / 146 µs | 6.9 µs / 7.9 µs / 14 µs | 2.7 µs / 26 µs / 35 µs | 3.0 µs / 7.5 µs / 9.2 µs | 10 µs / 20 µs / 25 µs | 1,382 |
| `hud-active-cpp` | 106 µs / 196 µs / 238 µs | 55 µs / 67 µs / 87 µs | 6.5 µs / 7.7 µs / 12 µs | 2.5 µs / 25 µs / 34 µs | 2.7 µs / 7.2 µs / 8.3 µs | 9.7 µs / 19 µs / 25 µs | 1,239 |

| Operation | Median | Allocations | With shared drop targets | Allocations |
| --- | --- | --- | --- | --- |
| `first-frame` | 13.1 ms | 202,416 | 8.5 ms | 95,527 |
| `pause-open`, the press | 5.0 ms | 99,755 | 0.46 ms | 3,526 |
| `pack-open`, the press | 14.9 ms | 216,521 | 7.8 ms | 84,662 |
| `pack-scroll`, one frame | 8.6 ms | 131,249 | 4.1 ms | 35,020 |

What it showed:

- The HUD takes about 1% of a 60 Hz frame while every value changes. An idle one composed and accepted a new presentation each frame, because the host projects its unchanged world again. An update that changes no state now [replaces nothing](../architecture/ui-model.md#implemented-c-runtime-facade), so such a frame takes 2.5 µs / 4.0 µs / 4.7 µs with 62 allocations, in either form of the HUD, and the host need not draw it.
- Opening the pause menu spent less than a tenth of its time in the profiled stages. The rest copied and checked the drop targets of all 2,000 slots, although no pack was open. Presentations now [share them until they change](../architecture/ui-model.md#implemented-c-runtime-facade). The last two columns are the same workloads with that change, over 10 samples.
- The [cooldown shader](#in-a-window) adds about 20 µs to a frame of the active HUD in either form (132 to 155 µs and 107 to 124 µs at the median, 10 samples on the same machine) and 200 to 240 allocations, for checking and copying its named parameters. An idle HUD costs the same as before.
- Opening the pack still composes and styles its first rows for most of its time.

An optimization follows a measured cost, matches the full-tree reference and belongs to the [performance candidates](../roadmap/backlog.md#performance).

### World-space views

A UI in the world is an ordinary UI drawn into a target the host places. The host projects anchors, distance, occlusion and off-screen direction into plain values, and turns a ray hit into a logical position. Tracking, both-eye rendering and depth composition stay with the host or an adapter, and core takes no world coordinates.

## Proposed adoption rules

- A capability enters core when a scenario fails without it and more than one kind of consumer can use it. Until then it is a composition in the reference application, and later perhaps in the kit.
- Each scenario runs from recorded input and time. External images are outside [Replay](../guides/external-texture.md#limits), and the check says so.
- A feature that both authoring paths offer gives equal semantics, layout and paint in both.
- Checks cover several viewports, scales and aspect ratios, long and Japanese text, and reduced motion.
- A physical controller, GPU, operating system or engine that was not tried is not described as supported.

## Open questions

Which compositions are used often enough to become the kit.
