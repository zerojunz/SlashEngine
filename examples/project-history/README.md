# Project history

Every command that changes a scene or a project file is recorded in `.slash/history`, field by
field and file by file, and a session's edits are grouped into changes
([project history](../../docs/reference/history.md)). In [main.cpp](main.cpp) a session opens a
two-entity project, adds a crate and moves and turns it, and then a text file is edited outside
the engine. `history.log` lists both changes newest first, `history.show` opens the newest one (the
outside edit) with its file's unified line diff and sizes, and `history.status` says what the store holds.
The crate is then moved twice more in separate changes: reverting the first move fails with a
conflict naming the later move, `include_later` reverts both, and reverting that revert puts both
moves back. Last, `history.snapshot` keeps the project (its files, the open world and a small frame) under
a label, and `history.log` with `snapshots` lists the snapshots (the new one and `start`). After a bad edit
of the crate and of the text file, `history.diff` shows what changed since "before cleanup" and
now, `history.restore` of "before cleanup" puts both back as one undo step, and `undo` makes the
bad edit again. The clock and writer are fixed, so [expected.txt](expected.txt) repeats.

**From a terminal.** When the session ends, a second one does what `slash-cli history snapshot` and
`slash-cli history restore` do ([cli](../../docs/reference/cli.md#history)): `snapshot_files` keeps
the project's files under a label (no world, no frame, and `unsaved_elsewhere` names any running
session whose world holds edits no file has), a file is scribbled on, and `restore_project` puts
the snapshot back after keeping what it replaced as `before restoring from a terminal`. It would
refuse, naming the session, while another session ran, and refuses a dropped world, which only a
running session can keep open. Like the CLI, the session names itself `slash-cli` first, so the
entries it writes carry that client.

**Shared history.** Last, two project copies in `mode: "shared"` (`desk-a` and `desk-b`) share a
`history/` store starting from the same scene. Non-overlapping edits to `crate` and `door` merge
cleanly with 0 conflicts on both machines. Overlapping edits to `crate`'s position produce one
conflict in `history.status` (`open_conflicts: 1`) and `history.conflicts`, resolved via
`history.resolve` (`take: "theirs"`); syncing the store back converges both machines to
`[80.0, 20.0]` with `open_conflicts: 0`. The example then corrupts `main.scene.json` with git
`<<<<<<<` markers and calls `resolve_file_from_history` to rebuild it cleanly, and ends with
`compact_store` trimming 4 older intermediate objects while keeping the 3 still needed.

**Remote history server.** Finally, the example starts a `history::HistoryServer` on `127.0.0.1:0`
with a bearer token and points two shared projects (`desk-a` and `desk-b`) at `server->url()`.
`desk-a` edits `crate` and saves (with background network push briefly paused so the explicit sync
shows the transfer), then calls `history.sync` to push 2 lines and 2 objects. `desk-b` calls
`history.sync`, pulling both lines and only the 1 object it didn't already have locally, and sees
`crate` at `[30.0, 20.0]`. The server is then stopped: a local edit and `close_change()` still
succeed non-fatally while `history.status` reports `remote_error` present, and an explicit
`history.sync` fails cleanly. The printed output omits the ephemeral port number and platform
socket error text so [expected.txt](expected.txt) repeats exactly.

```text
history.log {}
{"changes":[{"client":"outside","entities":[],"entries":1,"files":["notes.txt"],...},...]}
history.show {"id":"..."}
{"change":{...},"entries":[{"command":"outside","files":{"notes.txt":{"after_bytes":30,"before_bytes":23,"diff":"--- before\n+++ after\n@@ -1,2 +1,2 @@\n first line\n-second line\n+second line edited\n"}},...}]}
history.status {}
{"bytes":...,"changes":2,"dir":".slash/history","entries":4,"mode":"local","open_change":{"entries":1,"id":"...","label":"outside"},...}
history.revert {"id":"..."}
1 edit can't be reverted; see conflicts, or pass include_later to revert the later entries first
{"conflicts":[{"component":"Transform2D","entry":"...","expected":[96.0,180.0],"id":"crate","kind":"field","later":[{"client":"claude-code","id":"...","label":"component.set"}],"now":[128.0,180.0],"pointer":"/position","scene":"main.scene.json"}]}
history.revert {"id":"...","include_later":true}
{"files":[],"reverted":["...","..."],"scenes":["main.scene.json"]}
history.revert {"id":"..."}
{"files":[],"reverted":["..."],"scenes":["main.scene.json"]}
history.snapshot {"label": "before cleanup"}
{"files":3,"frame":{"height":270,"width":480},"id":"75ec0b49","scene":"main.scene.json","stored":2,"unsaved":true}
history.log {"snapshots": true}
["before cleanup","start"]
history.diff {"from": "before cleanup"}
{"files":{"added":[],"changed":[{"lines":"+1 -2","path":"notes.txt"}],"counts":{"added":0,"changed":1,"removed":0},"removed":[]},"from":"75ec0b49","to":"now","world":{"entities":{"changed":{"crate":{"Transform2D":["/position"]}},"counts":{"added":0,"changed":1,"removed":0}},"from":{"scene":"main.scene.json","unsaved":true},"to":{"scene":"main.scene.json","unsaved":true}}}
history.restore {"snapshot": "before cleanup"}
{"files":{"paths":["notes.txt"],"removed":0,"written":1},"label":"before cleanup","snapshot":"75ec0b49","world":{"reopened":true,"scene":"main.scene.json","unsaved":true}}
crate at [128.0,180.0], notes.txt first line\nsecond line edited\n
undo {}
{"can_redo":1,"can_undo":8,"undone":"history.restore"}
crate at [0.0,0.0], notes.txt oops\n
snapshot_files "from a terminal"
{"files":3,"id":"...","label":"from a terminal","stored":0,"unsaved_elsewhere":[]}
restore_project "from a terminal"
{"files":{"paths":["notes.txt"],"removed":0,"written":1},"kept":"...","label":"from a terminal","snapshot":"...","world":null}
notes.txt oops
history.log {"snapshots": true, "limit": 2}
["before restoring from a terminal","from a terminal"]
shared merge non-overlapping
{"desk_a":{"conflicts":0,"crate":[10.0,20.0],"door":[200.0,40.0]},"desk_b":{"conflicts":0,"crate":[10.0,20.0],"door":[200.0,40.0]}}
shared desk-a history.status {}
{"bytes":...,"changes":4,"dir":"history","entries":8,"machine":"desk-a","machine_id":"m1","mode":"shared","open_change":null,"open_conflicts":1,"snapshots":1,"teammates_waiting":0,"writers":2}
shared desk-a history.conflicts {}
{"conflicts":[{"at":"/entities/crate/components/Transform2D/position","base":[10.0,20.0],"component":"Transform2D","entity":"crate","id":"...","kind":"field","mine":[50.0,20.0],"mine_client":"agent","mine_entry":"...","mine_machine":"desk-a","path":"main.scene.json","pointer":"/position","scene":"main.scene.json","theirs":[80.0,20.0],"theirs_client":"agent","theirs_entry":"...","theirs_machine":"desk-b"}],"superseded":[]}
shared desk-a history.resolve {"conflict":"...","take":"theirs"}
{"choice":"theirs","conflict":"...","entry":"...","kind":"field","path":"main.scene.json","remaining_conflicts":0}
shared converged
{"desk_a":{"crate":[80.0,20.0],"open_conflicts":0},"desk_b":{"crate":[80.0,20.0],"open_conflicts":0}}
resolve_file_from_history "main.scene.json"
{"conflicts":0,"crate":[80.0,20.0],"deleted":false,"door":[200.0,40.0]}
compact_store
{"dry_run":false,"kept_objects":3,"removed_objects":4}
remote desk-a history.sync
{"applied_entries":0,"open_conflicts":0,"pulled_lines":0,"pulled_objects":0,"pushed_lines":2,"pushed_objects":2,"remote_set":true}
remote desk-b history.sync
{"applied_entries":2,"open_conflicts":0,"pulled_lines":2,"pulled_objects":1,"pushed_lines":0,"pushed_objects":0,"remote_set":true}
remote desk-b crate
[30.0,20.0]
remote offline status
{"edit_ok":true,"last_sync":"2026-11-22T13:06:02.000Z","remote_error_present":true,"remote_set":true}
remote offline history.sync
{"ok":false}
```

- A session records every command that changed the world or a project file: its client, the
  command and short params, and each changed field's before and after value. Large values are
  kept as content-addressed objects.
- A change groups one client's entries until it edits after 3 seconds of quiet, another client
  edits, `scene.save` runs or the session ends. `history.label` names the calling client's
  latest change in the session.
- An outside edit to a tracked file is found when a session polls (at most once a second) and
  recorded under the client `outside` with each file's before and after.
- `history.log` filters by `client`, `entity`, `path` and `since`, and pages newest first with
  `limit` and `before`. `history.show` takes any unique prefix of a change's or entry's ID of 4 or
  more hex digits; a file's text stays out unless `full: true` asks for it, and `values: false`
  leaves `$object` references and lists file paths only.
- `history.revert` reverses a change or entry on the project as it is now, as one undo step,
  preferring the session's open scene for its world edits and writing other scene files in
  canonical form. It refuses with the conflicts and the later entries that block them, or reverts
  those first with `include_later`; a dry run reports what it would do. Reverting a revert puts
  the change back.
- `history.snapshot` keeps every tracked file, the open world (even unsaved) and a frame fitting
  480x480 px under a label, writing only to the store; `history.log`'s `snapshots` lists them,
  with the worlds sessions dropped. It is refused inside a batch.
- `history.restore` puts a snapshot back (its files, and its world when `paths` doesn't limit it)
  as one history entry (`restores`) and one undo step; undo also puts back the open scene and
  whether it was unsaved. It refuses while another live session has open a scene it would write.
- `project.json`'s `history` object turns recording off (`"mode": "off"`) or keeps it in a shared
  folder (`"mode": "shared"`). Every host that serves a session opens a recorder unless its mode
  is off.
