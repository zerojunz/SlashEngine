# Editor

The editor that `slash-cli edit` opens, driven headless the way a person and an agent use it.
[main.scene.json](main.scene.json) has a crate, a ship with a mast and a flag under it, and a sky drawn
behind them.
[main.cpp](main.cpp) opens it in `editor::Editor` with the project's history recording, clicks and
types as a person would, calls the `editor.*` commands as an agent would, then draws frames and
uses the viewport's tools. [expected.txt](expected.txt) holds its
output.

```text
-- type [200, 90] into Transform2D.position
  | > component.set {"components":{"Transform2D":{"position":[200,90]}},"id":"crate"}
  | {"changed":{"Transform2D":{"position":[200.0,90.0]}},"id":"crate"}
```

- The scene panel lists every entity with an ID under its parent, through `Transform2D`,
  `Transform3D` and `Widget` `children`; a click selects one.
- The inspector shows every field of every component the selected entity has, as text. Enter
  sets a field with `component.set`, so it is one undo step and journaled like an agent's edit.
- The command bar runs any command, here `entity.create`; the console shows the command and its
  reply.
- Play takes the snapshot `editor.play`; Stop puts the world back, so the crate moved while
  playing is where it was.
- `editor.select`, `editor.state`, `editor.play` and `editor.stop` let an agent see and drive the
  same editor ([commands](../../docs/reference/commands.md#editor)).
- `editor::Frame` draws the game into a render target the size of the viewport and shows it in
  the editor's `target:viewport` picture: the pixel a quarter of the way down the viewport is
  the sky's blue.
- In the viewport, `editor.pick` finds the crate at its position and selects it; with the move
  tool, dragging its x handle 40 pixels right is one `component.set`; the wheel zooms the editor
  camera round the mouse, so the crate stays under it.
- `editor.prompt` asks a model for a change. A stand-in model answers here, so it runs offline:
  it calls `component_set` (the command `component.set` as a tool), then says what it did, and
  one `undo` takes back everything the prompt changed.
- The command palette finds `entity.create` by the start of its name and makes a form from its
  params' schema; Run sends `id` as typed and `components` as JSON. The scene panel's Assets tab
  places library assets in the viewport, and an agent does the same with `editor.place` (the
  library itself is in [examples/asset-library](../asset-library/)).
- The Scenes tab lists the project's scenes. The scene has unsaved edits, so `main.scene.json`
  opens in a new editor window; a stand-in prints the command instead. From Headless Mode,
  `slash-cli edit --attach` or an agent's `editor.open` opens the editor on the agent's running
  session ([docs](../../docs/reference/editor.md#from-headless-mode-any-time)).
- The History tab lists every change the example made, newest first (it prints three), from the
  project's [history](../../docs/reference/history.md); the session has no client name, so they
  are `agent`'s. Clicking the newest change shows what it did, and Revert change undoes it with a
  change of its own, so the lamp is gone. A label and Enter keep a snapshot, its picture kept as a
  thumbnail; after the crate moves, the snapshot's details say what differs from now, and Restore
  puts the crate back ([docs](../../docs/reference/editor.md#history)).

The panels, keys and commands are in [docs/reference/editor.md](../../docs/reference/editor.md).
