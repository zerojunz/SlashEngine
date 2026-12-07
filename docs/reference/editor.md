# The editor

The editor is a window for people to see, select, edit and tune a game while it runs. Headless
Mode is everything else: the CLI, MCP, JSON-RPC and REST, with or without a game window, which
is how agents work and is unchanged.

Status: current · Updated: 2026-12-07

## Two modes, one engine

| Mode | Opened by | For |
| --- | --- | --- |
| Editor | `slash-cli edit [<scene>]` | People: panels round the game, with every edit made in the window |
| Headless Mode | `slash-cli run`, `call`, `rpc`, `serve`, `slash-mcp` and the rest | Agents and scripts: commands over the CLI, MCP, JSON-RPC and REST |

Both run the same engine, scenes, commands and session. Every button, field and line in the
editor runs a [command](commands.md) through the game's session, as an agent would, so:

- Each edit is one undo step, journaled for [watching agents](watching-agents.md), and the same
  as an agent's.
- An agent connected with `slash-cli edit --serve` (or `slash-mcp --live`) edits the same world
  the person sees, and sees and drives the editor with the [`editor.*`](#commands) commands.
- Nothing can be done only by hand: the editor adds no edit that isn't a command.

## Opening it

```bash
cli=./build/dev/tools/slash-cli/slash-cli
$cli edit main.scene.json                    # the editor, on a scene
$cli edit main.scene.json --serve            # and agents edit it with you (see serve)
$cli edit --headless --ticks 60 --scene main.scene.json   # no window: prints editor.state
```

`edit` takes [`run`](cli.md#run)'s options, except the Autopilot ones; its first argument, when
it isn't an option, is the scene. It starts in edit mode, with the game paused.

## The window

| Panel | Where | What it does |
| --- | --- | --- |
| Toolbar | Top | Play and Stop, Pause and Resume while playing, Step (one tick), Undo, Redo and Save, then the mode, scene, entity count and tick |
| Scene | Left | Every entity with an ID, under its parent (through `Transform2D`, `Transform3D` and `Widget` `children`), roots in ID order. Click one to select it; Add entity makes one and selects it |
| Viewport | Middle | The game, drawn at the window's pixel density into a render target the editor shows as `target:viewport` ([UI and text](ui-text.md)). The game's controls lay out in it |
| Inspector | Right | The selected entity's components, each with Remove, and every field of each, defaults too, as text. Enter sets a field with `component.set`; the box below adds a component by name; Delete destroys the entity |
| Console | Bottom | Each command the editor ran, with its params, then its result or error in red; the newest 200 lines |
| Command bar | Bottom | Runs any command: its name, then its params as JSON, such as `entity.create {"id": "crate"}` or `undo` |

Inspector fields hold JSON (`[64.0, 32.0]`, `true`, `{"x": 1}`), except a string field, which
takes its text as it is. A field that isn't valid JSON leaves the value as it was and says why in
the console. The inspector follows the world as it changes: after every command, whoever ran
it, and every 15 ticks while the game plays, though never a field being typed in.

### Play and Stop

Play takes the snapshot `editor.play` ([`world.snapshot`](commands.md#worldsnapshot)) and plays.
While it plays, the mouse and touches over the viewport and every key go to the game, moved into
the viewport's pixels. Stop pauses, puts the world back with
[`world.restore`](commands.md#worldrestore), forgets what systems kept between ticks
(`World::reset_state`) and returns to edit mode, so what happened while playing is gone.

### Keys

| Key | Does |
| --- | --- |
| F5 | Play |
| Shift+F5 | Stop, also while the game plays |
| Ctrl+Z (Cmd+Z) | Undo |
| Ctrl+Shift+Z, Ctrl+Y | Redo |
| Ctrl+S | Save the scene (`scene.save`) |
| Delete | Destroy the selected entity |

Keys go to the field being typed in first, then to the game while it plays, then to these.
Gamepads always go to the game.

## Commands

The editor adds these to its session, so agents (`--serve`, `slash-mcp --live`) see and drive
the editor a person is using. Headless Mode has no editor and no `editor.*` commands.

| Command | Does |
| --- | --- |
| [`editor.state`](commands.md#editorstate) | The mode, whether the game plays, the selection, the viewport's rect, how many entities the scene panel lists, the inspector's fields and the console's last line |
| [`editor.select`](commands.md#editorselect) | Selects entities, the first in the inspector |
| [`editor.play`](commands.md#editorplay) | Plays from the world as it is, as Play does |
| [`editor.stop`](commands.md#editorstop) | Stops and puts the world back, as Stop does |

## In C++

`engine/editor` (`slash/editor/editor.hpp`) is the editor: `editor::Editor` holds its panels as
controls in a world of its own, built from the engine's own UI components as the debug overlay
is, and `editor::Frame` draws a frame of it. `slash-cli edit` is `run --editor`. A host:

```cpp
slash::editor::Editor editor(session);              // starts paused, in edit mode
slash::editor::register_commands(commands, editor);
reader.set_filter([&](const input::Event& e) { return editor.handle(e); });
// each tick, before the game steps:
editor.update(window_size, tick_seconds);
// each frame:
frame.draw(editor, session.world(), game_canvas, game_options, window_options);
```

`tests/test_editor.cpp` drives it with clicks and typing as a person would, and
[examples/editor](../../examples/editor/) does the same headless.

## What comes next

Roadmap item 29 ([roadmap](../roadmap.md#agent-built-worlds-and-smart-npcs)) builds the rest in
order: selecting, moving, turning and scaling in the viewport with 2D and 3D cameras; a prompt
panel for text and image prompts on any model in `providers.json`; a code panel for gameplay C++
with build errors inline and hot reload; a palette that gives every command a form, and the asset
library; and co-editing with outside agents.
