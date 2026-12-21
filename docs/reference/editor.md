# The editor

The editor is a window for people to see, select, edit and tune a game while it runs. Headless
Mode is everything else: the CLI, MCP, JSON-RPC and REST, with or without a game window, which
is how agents work and is unchanged.

Status: current · Updated: 2026-12-17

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

## From Headless Mode, any time

An agent can be working headless, in `slash-mcp`, `slash-cli rpc` or `serve`, when the person
wants to look. Either of these opens the editor on that session, with nothing restarted:

```bash
$cli edit --attach                 # the newest session in the project that takes an editor
$cli edit --attach 20261207-120000-claude-code   # or one by ID (slash-cli watch --list)
```

or the agent calls [`editor.open`](commands.md#editoropen) when the person asks it to show the
game. The editor finds the session in `.slash/work/sessions.json` and reaches it through its
[watch server](watching-agents.md#watch-servers) with the session's edit token, so the session
needs `project.json`'s `work.serve` (on by default). Then:

- The viewport shows the session's world, mirrored again whenever its journal grows, and every
  250 ms while the game plays there, so the agent's edits appear as they land; the console lists
  the agent's commands.
- The person's edits, undo, redo, Play and Pause go to the session, and are journaled under the
  client name `editor`, so the agent sees them in its journal and its next `world.query`. Reads
  (the inspector, the scene panel, `entity.get`) read the mirror, with no round trip. The
  `editor.*` commands stay the editor's own.
- Commands run between the agent's own, as watchers' requests do, so the two never race. A
  [pause](watching-agents.md#steering) holds only the agent: the person's edits still go in, and
  the agent's notes stay for the agent.
- Play and Stop play and pause the session's game, and put nothing back: the game and its
  history are the session's. A dry run (`editor.place` with `dry_run`) is refused, as it would
  edit the session for real.
- When the session ends, the editor keeps its last world and edits it on its own; the console
  says so.

The editor is a program of its own: closing the agent's host, or the editor that opened it from
the Scenes tab, leaves it open.

The status bar says `attached to <session>`, and `editor.state` has `attached`.

## The window

| Panel | Where | What it does |
| --- | --- | --- |
| Toolbar | Top | Play and Stop, Pause and Resume while playing, Step (one tick), Undo, Redo and Save; the viewport's tools (Select, Move, Rotate, Scale), Game view, Code and Commands (the [palette](#the-command-palette)); then the mode, scene, entity count and tick |
| Scene | Left | Every entity with an ID, under its parent (through `Transform2D`, `Transform3D` and `Widget` `children`), roots in ID order. Click one to select it; Add entity makes one and selects it. Its Assets tab is the [asset library](#assets), its Scenes tab the project's [scenes](#scenes) and its History tab the project's [history](#history) |
| Viewport | Middle | The game, drawn at the window's pixel density into a render target the editor shows as `target:viewport` ([UI and text](ui-text.md)), through the editor camera in edit mode. Click to select, drag handles to move, turn and scale ([below](#the-viewport)). The game's controls lay out in it |
| Code | Middle, in the viewport's place | The game's C++, with the files on the left, line numbers, and the last check's errors in the gutter and under the text ([below](#code)) |
| Inspector | Right | The selected entity's components, each with Remove, and every field of each, defaults too, as text. Enter sets a field with `component.set`; the box below adds a component by name; Delete destroys the selection |
| Console | Bottom | Each command the editor ran, with its params, then its result or error in red; the newest 200 lines |
| Command bar | Bottom left | Runs any command: its name, then its params as JSON, such as `entity.create {"id": "crate"}` or `undo` |
| Prompt | Bottom right | Asks a model for a change in words, with images and the view: it edits the world with the engine's commands ([below](#prompts)) |

Inspector fields hold JSON (`[64.0, 32.0]`, `true`, `{"x": 1}`), except a string field, which
takes its text as it is, as does an unset (`null`) field given text that isn't JSON. A field that
isn't valid JSON leaves the value as it was and says why in the console; Enter on a field left as
it was sets nothing. The inspector follows the world as it changes: after every command, whoever ran
it, and every 15 ticks while the game plays, though never a field being typed in: its rows wait until it is done, even when the entity
gained or lost a component meanwhile. Step runs one tick of the world as it is, in edit mode too,
and is one undo step.

### The viewport

In edit mode a click in the viewport selects what is under it, as
[`editor.pick`](commands.md#editorpick) finds it: the 2D item drawn last that covers the point,
else the 3D shape the ray through the point meets first (of two it meets together, the smaller),
else an entity's origin. Shift+click adds to the selection or takes
out; a click on nothing selects nothing. Each selected entity is outlined.

The tool (Q, W, E, R or the toolbar; [`editor.tool`](commands.md#editortool)) draws handles on
the first selected entity, red for x, green for y and blue for z:

| Tool | Handles | Dragging |
| --- | --- | --- |
| Select | None | |
| Move | A tip on each world axis, a square in the middle | A tip moves along its axis; the middle, or the entity itself, moves freely (in 3D, across the screen at its depth) |
| Rotate | A ring; in 3D also a tip on each world axis | The ring turns it as the mouse goes round (2D), or round the view's axis (3D); a tip turns it round that axis |
| Scale | A square tip on each of its own axes, and one in the middle | A tip scales that axis, doubling it at twice the handle's length; the middle scales every axis |

The entity follows the mouse as it drags, and the release makes one
[`component.set`](commands.md#componentset) of what changed on its `Transform2D` or
`Transform3D`, in its parent's space: one undo step, as any other edit. Ctrl (Cmd) snaps a move to
8 pixels in 2D or half a meter in 3D, a turn to 15 degrees and a scale to tenths. Escape drops the
drag, leaving the entity as it was.

The editor camera shows the world in edit mode once it moves, until Game view resets it to the
game's cameras ([`editor.camera`](commands.md#editorcamera)); Play always shows the game's.

| Input | 2D | 3D |
| --- | --- | --- |
| Wheel | Zooms round the mouse | Moves nearer or farther |
| Middle drag, Alt+left drag | Pans | Orbits round the target |
| Right drag, Shift+middle drag | Pans | Pans |
| F | Centers on the selection | Orbits round the selection |

### Prompts

The prompt panel sends what you type to the model `providers.json`'s `assistant` role names
(its `default` without one, [AI providers](providers.md)), with the engine's commands as its
tools: the ones agents use most (`mcp::core_commands`, [protocols](protocols.md)), less those that run the game,
replace the scene or move the history (undo, redo, `world.snapshot`, `world.restore`), plus
`editor.select`. A call to any other command fails as the model's tool result; it doesn't run. The model reads and edits the open world with them,
each call a command through the session as yours are, and the panel lists each call in blue,
failures in red, and the reply in green as it streams. Each request carries the scene's size, the
viewport's, and the selected entities as `entity.get` returns them, so "this" and "it" mean the
selection.

- Mention a project image as `@textures/ref.png` to send it (a file in the project, 20 MB at
  most); View sends a picture of the viewport as the next frame draws it, or the text alone if no
  frame comes within 120. Both need a model that takes images.
- Everything one prompt changed is one undo step and one [history](history.md#changes-and-labels)
  change, labelled `prompt: ` and its first words. Undo,
  Redo, Play and the editor's own edits wait while a prompt runs. If the history moves anyway,
  such as by an agent's `undo`, the prompt's edits stay separate steps.
- A tool's result is cut to 24,000 characters for the model. The conversation keeps 80 messages,
  dropping its oldest turns, and images only in the last turn.
- Stop ends a prompt, keeping what it did so far; a prompt stops by itself after 16 rounds of
  calls. New starts a new conversation: until then each prompt carries the ones before it.
- Prompts edit the world as authored: they wait for Stop while the game plays.

An agent sends one with [`editor.prompt`](commands.md#editorprompt), and reads how it went in
`editor.state`'s `prompt`.

### Code

Code (the toolbar button, or [`editor.code`](commands.md#editorcode)) shows the game's C++ in
the viewport's place: every file under `project.json`'s `gameplay.sources`
([`code.list`](commands.md#codelist)) on the left, and the one picked on the right, with line
numbers and C++ colors. Save (Ctrl+S while the panel shows):

1. writes the file with [`code.write`](commands.md#codewrite), one undo step;
2. compiles what changed with [`build.check`](commands.md#buildcheck): each error and warning
   in the file gets a mark in the gutter, and the first few show under the text;
3. when it compiles, swaps the new code into the world with
   [`gameplay.build`](commands.md#gameplaybuild), so the game runs it at once, its entities kept.

Check runs step 2 alone. Steps 2 and 3 need a compiler: `slash-cli edit` and `slash-mcp` have
one; elsewhere Save only writes. A file changed by someone else, such as an agent's or a
prompt's [`code.edit`](commands.md#codeedit), shows as it is now while the panel holds no
unsaved changes. With unsaved changes, picking another file fails until they are saved, and a
second click on that file drops them; a Save that finds the file changed on disk since it was
opened says so, and a second Save writes over that change. Prompts can write code too: the prompt panel's model has the `code.*` commands
and `build.check`.

### The command palette

Ctrl+Shift+P (Cmd+Shift+P), or Commands in the toolbar, opens the palette over the viewport:
every command the session has, the editor's own and a running game's too. Words find commands
whose name or description holds them all, names that start with what was typed first. Enter or
a click picks one, and the palette becomes a form made from its params' schema
(`engine.describe` with `full`): a field for each param, required ones first and marked `*`,
each param's description as its tooltip. The `id` of an `entity.*`, `component.*`, `prefab.*`
or `editor.*` command starts as the selection. Run sends the form as the command bar would: a
string field's text as it is, a field of no one type (such as an enum) as JSON or else as a
word, the others as JSON, empty fields left out; the result, or the error in red, shows under
the form and in the console. Back returns to the list; Escape closes it, and it opens again at
the list.

### Assets

The scene panel's Assets tab lists the [asset library](asset-library.md)'s assets
([`asset.search`](commands.md#assetsearch)), 30 at most, found by the words typed above them.
Click one, then click in the viewport where it goes (or Place in the middle); Escape or a
second click on it drops it. Placing copies it into the project's `assets` folder, named from its
description and ID (`assets/red-heart-icon-a1b2c3.png`), with
[`asset.use`](commands.md#assetuse), then:

- an image becomes an entity with a `Sprite2D` of it and a `Transform2D` at that point of the 2D
  world, through the editor camera;
- a model becomes an entity with a `Model3D` of it and a `Transform3D` on the ground (`y = 0`)
  under the point, as the 3D camera sees it;
- a sound or music is only copied.

The copy and the entity are one undo step, and the entity is selected. A copy already in
the project is used as it is, as it may have been changed since. A model under a point where no
ground shows (the sky) goes on the ground 10 m ahead; the ground point is never more than 1 km
away. An agent places assets
with [`editor.place`](commands.md#editorplace).

### Scenes

The scene panel's Scenes tab lists the project's `.scene.json` files
([`project.map`](commands.md#projectmap)), the open one standing out, so any scene can be
checked at any time. Click one to open it:

- here, with [`scene.open`](commands.md#sceneopen), when the scene open now has no unsaved edits
  (`Session::unsaved`: an edit or undo since it was last opened, made or saved);
- else in a new editor window (`slash-cli edit <scene>`, a program of its own), so nothing is
  lost; and always so while attached to an agent's session, whose scene stays the agent's.
  Saving, or a batch that saves, leaves nothing unsaved; Play and Stop keep whether it was.

The Entities tab shows the open scene's entities again.

### History

The scene panel's History tab shows the project's [history](history.md): every change any
session, editor or terminal made, and the snapshots kept. It is made only from the `history.*`
commands, so it shows what an agent sees. While it is shown, its details take the entity
inspector's place; another tab gives the inspector back. Two toggles pick Changes (the one it first
opens on) or Snapshots, and a dedicated Conflicts toggle sits on its own row below them (visible
in shared mode or when conflicts exist, showing `Conflicts (N)` when shared conflicts are open).
The tab keeps the list last shown.

**Changes** holds the changes newest first, each beside a strip of its client's color. A session
records its changes under its client's name, or `agent` when it has none.

| Client | Color |
| --- | --- |
| `editor` | Light blue |
| `outside` (edits made outside any session) | Grey |
| `slash-cli` | Pale yellow |
| Any other | One of eight, by a hash of its name (`editor::client_color`), so an agent keeps its color from run to run |

A row's first line is the change's label. Its second is `<client> · <HH:MM:SS> · <n> entries`
(or `<client> @ <machine> · <HH:MM:SS> · <n> entries` for a teammate's change, detected by
comparing the entry's writer machine ID prefix against `machine_id` from `history.status`, falling
back to `machine` names when either ID is absent), then `· +<added> −<removed> ~<changed>`
entities when any is not 0 and `· <n> files` when it touched files. Its tooltip gives the label in
full, then up to 20 of its entities and up to 20 of its files. More shows the next page.

Clicking a change asks [`history.show`](commands.md#historyshow) once and shows its details:
- the row's two lines and Revert change;
- each entry with its command and time, and a Revert button;
- each field's before and after: `crate Transform2D/position: [3.0,0.0] → [5.0,0.0]`, with
  `(default)` for a field at its default and `(none)` for a component or entity key that wasn't
  there; `added lamp` and `removed lamp` for whole entities;
- each file's `+<a> −<b>`, with its diff's lines in green and red, or `binary`, `too_large` or
  `missing` when there is no text to compare.

Lines a cap leaves out are counted in `… <n> more lines`, and a value cut short ends in `…`.

Revert change, and an entry's Revert (`entry: true`), call
[`history.revert`](commands.md#historyrevert), which undoes it with a change of its own. The note
under the list then says `Reverted <n> entries`. When later changes touched what it would put
back, the revert is refused. The note then says why in red, and the details list what blocks it
under `Blocked by`: each conflict with the clients and labels of its later entries. Then come
Revert those too (`include_later`), when some conflict has later entries, and Cancel. Any other
refusal (another session has the scene open, unsaved edits, a prompt running) shows in red in the
note.

**Snapshots** lists the snapshots newest first, ending with `start`. Each has a picture of the
game, its label, and `<HH:MM:SS> · <client>` (`checkpoint <n>` or `dropped` in the client's
place), with `· unsaved` when the world held edits no file had. Pictures come from `history.show`
with `frame`, one a tick while the list is shown and none while it is hidden. Each is shrunk to
fit 192 by 144 pixels and kept in the session's assets as `made:editor/history/<id>.png`, so
[`asset.list`](commands.md#assetlist) shows them. A snapshot with no picture shows a plain rect
in its place: one with files only (from `slash-cli history snapshot`), a dropped world, or a
frame lost from the store.

To keep a snapshot, type a label and press Snapshot, or Enter. That calls
[`history.snapshot`](commands.md#historysnapshot); the field clears and the Snapshots list shows,
the new snapshot first and opened. With no label nothing is kept and the note says
`Name the snapshot first`. The command's own refusals also show in red in the note, such as
`snapshots wait until the game stops playing` or a prompt running.

Clicking a snapshot shows:
- its picture as `history.show` gives it, kept as `made:editor/history/open.png`. It is asked
  each time a snapshot is opened, unless the snapshot has none.
- the row's second line, and `<n> files · <scene>` (`world only` for a dropped world);
- Restore;
- Compare with now: `<n> files differ, <m> entities differ` from
  [`history.diff`](commands.md#historydiff). It is asked when the snapshot opens and again
  whenever the list is read again, so it follows edits. A side the snapshot doesn't hold is left
  out (`Nothing to compare with` when neither is left), and a failed diff says
  `Can't compare: <why>` in red.

Clicking the open snapshot again asks nothing.

Restore calls [`history.restore`](commands.md#historyrestore), as one undo step. The note says
`Restored <label>` (a dropped world's label is `dropped: <scene>`), or in red why not: for
example, another session has the scene open (it names that session's client), or
`restores wait until the game stops playing`. A change, a snapshot and a conflict are never open
together: opening one closes the others.

**Conflicts** lists open shared-history conflicts from
[`history.conflicts`](commands.md#historyconflicts), showing each conflict's path, pointer or line
range, kind and short ID. Clicking one shows its details in the inspector: path, kind, ID, `base`
(when present), `mine` (with client and machine), and `theirs` (with client and machine), plus:
- **Mine** and **Theirs** buttons, calling [`history.resolve`](commands.md#historyresolve) with
  `take: "mine"` or `take: "theirs"`;
- for `field`, `json` and `text` conflicts, a text field and **Use value** button (or Enter),
  calling `history.resolve` with `value` (parsed as JSON for `field`/`json` when valid, otherwise
  sent as a literal string, and always a string for `text` — so typing `mine` or `theirs` resolves
  to that literal string).

Any refusal from `history.resolve` shows in red in the conflict detail panel and the note. After a
successful resolve, the conflict list and Changes feed refresh. When `history.conflicts` reports
`superseded` resolutions, they appear below the list as dimmed notes.

While the tab is shown, the editor asks [`history.status`](commands.md#historystatus) every
`kHistoryPollTicks` ticks. It reads the list again only when the counts that call gives move
(`entries`, `snapshots`, `changes`, `bytes`, `teammates_waiting` or `open_conflicts`), so another
session's change or an arriving conflict shows within half a second at 60 ticks a second.

The editor's own edits read the list at once, or at the next ask during a burst, so a burst costs
at most two reads per poll interval. Attached to an agent's running game, only the poll reads it,
since the game moves the session as it plays. A read asks for as many changes as are shown, up to
`history.log`'s limit, so More's pages stay. Hidden, the tab asks nothing.

When `history.status` fails (no history, or `history.mode` `"off"`):
- the note says why;
- the lists' toggles pick nothing and Snapshot is disabled;
- nothing more is asked until the tab is shown again.

| Limit | Value |
| --- | --- |
| Changes a page | 50 (`kHistoryRows`) |
| Changes a read | 200 (`history.log`'s most) |
| Ticks between asks of `history.status` | 30 (`kHistoryPollTicks`) |
| Lines in the details | 200 |
| Lines of one file's diff | 40 |
| Characters of a value | 120 |
| Conflicts listed, later entries each | 20, 3 |
| A snapshot's picture in the list | Shrunk to fit 192 by 144 pixels |

### Play and Stop

Play takes the snapshot `editor.play` ([`world.snapshot`](commands.md#worldsnapshot)) and plays.
While it plays, the mouse and touches over the viewport and every key go to the game, moved into
the viewport's pixels. Stop pauses, puts the world back with
[`world.restore`](commands.md#worldrestore), forgets what systems kept between ticks
(`World::reset_state`) and returns to edit mode, so what happened while playing is gone. Undo
and redo while playing cover only what was done while playing; after Stop, undo goes on from the
last edit before Play. An agent's [`play`](commands.md#play) (with `--serve`) plays as the Play
button does, from a snapshot taken before the game's first tick, so Stop puts that world back.

### Keys

| Key | Does |
| --- | --- |
| F5 | Play |
| Shift+F5 | Stop, also while the game plays |
| Ctrl+Z (Cmd+Z) | Undo |
| Ctrl+Shift+Z, Ctrl+Y | Redo |
| Ctrl+S | Save the scene (`scene.save`), or the file while the code panel shows |
| Delete, Backspace | Destroy the selected entities, as one undo step (an entity under another selected one goes with it) |
| Q, W, E, R | The Select, Move, Rotate and Scale tools |
| F | Center the editor camera on the selection |
| Ctrl+Shift+P (Cmd+Shift+P) | Open or close the command palette, wherever focus is |
| Escape | Close the palette, drop a drag in the viewport, or drop the asset to place |

Keys go to the text field with focus first, then to the game while it plays, then to these; a
click away from the field gives them back. An input method's text (IME) goes where keys go.
Gamepads always go to the game.

## Commands

The editor adds these to its session, so agents (`--serve`, `slash-mcp --live`) see and drive
the editor a person is using. Headless Mode has no editor; its hosts add only `editor.open`.

| Command | Does |
| --- | --- |
| [`editor.open`](commands.md#editoropen) | From Headless Mode: opens the editor on the session for the person at the machine |
| [`editor.state`](commands.md#editorstate) | The mode, whether the game plays, the selection, the viewport's rect, how many entities the scene panel lists, the inspector's fields and the console's last line |
| [`editor.select`](commands.md#editorselect) | Selects entities, the first in the inspector |
| [`editor.tool`](commands.md#editortool) | Picks the viewport's tool |
| [`editor.pick`](commands.md#editorpick) | The entity shown at a point of the viewport, and selects it if asked |
| [`editor.camera`](commands.md#editorcamera) | Reads, moves, focuses or resets the editor camera |
| [`editor.prompt`](commands.md#editorprompt) | Sends a prompt from the prompt panel |
| [`editor.code`](commands.md#editorcode) | Opens a file in the code panel, or shows or hides it |
| [`editor.place`](commands.md#editorplace) | Places a library asset in the viewport, as the Assets tab does |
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

`Frame::draw` draws the game through `Editor::view2d` and `view3d` (the editor camera, as
`CanvasOptions::view2d` and `view3d`) with `CanvasOptions::contents` set, and hands what it drew
to `Editor::frame_drawn`, which picks and outlines from it with `debug::Placement`, the same
placement the [watch window](watching-agents.md) outlines agents' edits with.

`tests/test_editor.cpp` drives it with clicks and typing as a person would, and
[examples/editor](../../examples/editor/) does the same headless.

`server::Attached` (`slash/server/attach.hpp`) is the attached editor's side: it finds the
session, sends the local session's commands there through `Session::set_forward`, and mirrors the
world into it with `Session::mirror`, from `server::Follower`. `server::Work::add_editor_command`
adds `editor.open` to a headless host's registry.
