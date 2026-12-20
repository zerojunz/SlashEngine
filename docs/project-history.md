# Project history

The design for the engine's own version control: every change to a project recorded field by
field and file by file, any change reverted in one call or click, snapshots restored in one step,
and the history kept on one machine or shared with a team. For people and agents building it.

Status: draft · Updated: 2026-12-21

## Why

Agents make most of a project's changes. A person must see each one and take back any of them,
without losing what came after. Today:

| Piece | What it keeps | What it can't do |
| --- | --- | --- |
| Undo and redo (`Session::undo_`) | A `SavedWorld` and the file and undo calls of each command, in memory | Only the last step goes back; it is gone when the session ends |
| `world.snapshot` | Up to 100 copies of the entities, in memory | No files; gone with the session |
| Checkpoints (`engine/command/src/checkpoints.cpp`) | Snapshots in the history store with a `checkpoint` block (files, world, frame) | Need history on; `slash-cli work restore` runs only while no session does |

Decisions (owner, 16 Dec 2026):

- The history is the engine's own, not git.
- Each project picks local or shared.
- Shared history moves as plain files first (git, a sync service or a network share), then also
  through a history server, on one storage format (option C).
- Teammates get a scene's edits when it is saved, not live.
- The editor and history work should be as versatile as three.js and as detail-oriented as
  Unreal.

## Goals

1. Record every command that changes the world or a project file, durably and across sessions:
   who, when, and each field's and file's value before and after.
2. Revert any change, or one command in it, in one call or click, with later changes kept. A
   revert that would undo a later change refuses and names it, or reverts it too when asked.
3. Snapshots: the whole project (files and the open world) under a label, restored in one step
   while a session runs, and the restore itself revertable.
4. Local or shared per project. Shared history merges teammates' changes field by field.
5. Cheap for agents: summaries first, values on request, paged.
6. One History panel in the editor where each change has a Revert button.

## Non-goals

- Replacing git for anything outside the project folder, or reading git's history.
- Named branches a person creates and switches between. Each writer's changes form its own line,
  and snapshots mark points; branches can come later on the same format.
- Live co-editing across machines: teammates get a scene's edits when it is saved. The history
  server could carry unsaved edits later.
- Versioning runtime state that isn't in scenes or files (physics bodies, particles, audio).
- Recording ticks of a playing game. History records commands, not the simulation.

## Anti-goals

- Commands that feel slower. Recording must stay under 1 ms a command for a 1,000-entity scene.
- A store that breaks when a sync service copies half a file.
- Merges that silently drop a person's work.

## Words

| Word | Meaning |
| --- | --- |
| Entry | One recorded command: who, when, the command and what it changed |
| Change | A run of entries from one client, shown and reverted as one |
| Snapshot | The whole project at one moment, under a label |
| Writer | One session on one machine; each writes its own log |
| Store | The folder holding the history |

## Settings

`project.json`'s `history` (added to `$cli schema project`):

| Field | Default | Meaning |
| --- | --- | --- |
| `mode` | `"local"` | `"local"`, `"shared"` or `"off"` |
| `dir` | `.slash/history` local, `history` shared | Where the store is, inside the project |
| `ignore` | `[".slash/", "build/", ".git/", "node_modules/"]` | Paths never tracked, plus the store itself |
| `max_mb` | `1024` | Local only: past this, old entries lose their values (summaries and snapshots stay) |
| `server` | none | A history server's URL or a shared store folder outside the project |
| `token_env` | `"SLASH_HISTORY_TOKEN"` | The variable holding the server's token |

Games made by `slash-cli init` start with local history on.

## Store

One format for both modes. Nothing in it is ever changed after it is written, so any file sync
merges two copies by taking both.

```text
<store>/
  format.json                 {"format": 1}
  objects/ab/cdef….z          content by SHA-256 (slash/core/sha256.hpp), compressed
  logs/<machine>/<session>.jsonl   one writer's entries, appended only
  snapshots/<id>.json         one snapshot's manifest
```

- **Objects:** file contents, large values and snapshot worlds, named by the SHA-256 of their
  bytes. Written whole to a temporary name and moved into place (`platform::rename_file`).
  Compression uses a permissive library pinned in `cmake/dependencies.json` (none is pinned
  today; zstd or miniz, the builder's pick, with a `licenses` test entry).
- **Logs:** one per writer, so two sessions never append to one file. A reader skips a last line
  with no newline or bad JSON (a sync still copying it). `<machine>` is a random ID kept in
  `~/.slash/machine.json` (`SLASH_HOME` moves the folder; a project whose host can't use it keeps
  one in `.slash/history-state/`); `<session>` is the work journal's session ID.
- **Snapshots:** a manifest names each tracked file's object, the open world's object, a frame's
  object, the label, the writer and the last entry it includes.
- **Machine state** (never shared, in `.slash/history-state/`): the index of tracked files
  (path, size, modified time, hash), which other writers' entries are applied here, and open
  conflicts.

### An entry

One line of a log:

```json
{"id": "9f2c41d0", "n": 12, "time": "2026-12-16T10:04:05.120Z", "client": "claude-code",
 "change": 4, "command": "component.set", "params": {"id": "crate"},
 "seen": {"m1/20261216-100000-a1b2": 11},
 "world": {"scene": "levels/yard.scene.json",
           "changed": {"crate": {"Transform2D": {"/position": [[64, 180], [96, 180]]}}},
           "added": {}, "removed": {}},
 "files": {"textures/crate.png": ["<before hash>", "<after hash>"]}}
```

- `id`: the first 8 hex digits of the SHA-256 of the line, longer when needed to be unique.
- `change`: the change it belongs to, numbered within the writer.
- `seen`: the other writers whose last entry this writer saw move since its previous entry,
  each with that entry's `n`, so merges know the order. A writer's first entry (and its first
  after it reopens) names every writer it sees; an entry for which none moved has no `seen`. A
  reader wanting the whole view at an entry carries each writer's highest `n` forward along the
  log up to it. Each other log is read from its end (`platform::read_file_tail`), back past
  labels and a line still being written, at most once a second.
- `world.changed`: by entity, component and JSON Pointer, `[before, after]`. A value over 4 KiB
  is an object hash. Arrays and strings are one value each (a tile layer's rows, `children`).
- `world.added` and `removed`: each entity's whole scene form, inline or as an object.
- `world.scene`: the scene file the world belongs to, or `""` for an unsaved one.
- `files`: path to `[before, after]` hashes, `null` for no file. Params are shortened as the
  work journal shortens them, secrets left out.

Entries are computed from what each command already has: the `SavedWorld` before it, the world
after it and `world::diff_scenes`, which names the entities and components to diff field by
field, plus the files it staged or recorded (`stage_file`, `add_undo_file`,
`record_file_step`). Only the entities `diff_scenes` names are diffed, which keeps recording
cheap.

### What gets recorded

| Source | Recorded as |
| --- | --- |
| A command that changed the world or a file | An entry under its client |
| `undo`, `redo` | An entry with what they changed, and `reverts` or `reapplies`, an array naming the reverted or reapplied entries |
| A tracked file changed outside a command (an IDE, git, an export from Blender) | An entry under the client `outside`, found when the session starts and before each outermost command, history commands included (at most once a second, and never waiting for another session's lock) |
| Hot reloads (`asset.reload`, `gameplay.reload`) | Nothing new: the outside entry already holds the file |
| Commands while the editor plays (between `set_aside_history` and `bring_back_history`) | Nothing |
| `scene.open`, `scene.new`, `world.restore` | Nothing, as they change no project content; when they throw away unsaved edits, a `dropped` line keeps that world as an object, which `history.restore` can reopen. A batch with one of them is an entry of the files it writes |
| Commands that change only session state (`input.inject`, `work.plan`, the editor's selection and camera) | Nothing |
| Appends to a tracked file (the storyboard journal) | A file entry, as any file change |

`history.revert` and `history.restore` promise to put back tracked files and scene content,
nothing else.

Outside edits are found once per machine (my call):

- The machine's sessions share one index of tracked files, updated under a lock file
  (`.slash/history-state/index.lock`).
- Writes the history makes itself (revert, restore, applying teammates' entries) update the index
  as they write, so no session sees them as outside edits.
- An outside entry is keyed by its path and before and after hashes; a session that finds the
  index already moved on records nothing.
- Each machine records its own outside edits. A teammate's outside entry whose after the file
  already holds (both ran the same `git pull`) is marked applied.

The first time a project's history opens, a snapshot named `start` records every tracked file.

### Open worlds and scene files

The scene file is the saved truth; an open world's unsaved edits are drafts of the session that
made them (owner, 16 Dec 2026: teammates get edits at save).

- An entry made while the world has unsaved edits is marked `draft`. `scene.save`'s entry carries
  the file change, which is what teammates apply.
- Reverting an entry whose scene this session has open acts on the open world, as an unsaved
  edit. When no session has it open, it acts on the file. When another session has it open, it
  refuses and names that session (my call).
- Applying a teammate's saved scene writes the file, and each session here that has the scene open
  applies the same fields to its world, so its next save keeps them. A field that session changed
  without saving is a conflict.
- Each session with a recorder publishes the scene it has open in
  `.slash/history-state/open/<session>.json` (`{"scene", "client", "pid", "unsaved"}`), written
  atomically when the session starts, when its client names itself and after each command that
  leaves another scene open or changes whether its world is saved, and removed when the recorder
  closes. Readers skip files that don't parse
  or whose process is gone.
- Entries whose world is unsaved are recorded with scene `""`. Another writer's `""` entry is
  about that session's own unsaved world, not this one's: a revert treats it under a name no file
  can have, so it neither blocks this session's unsaved edits nor reverts here. Reverting edits
  made before a session's first save works only while that world is still the unsaved one the
  session has open: this session's own `""` entries from a world that `scene.new`, `scene.open`,
  `replay.run` or `replay.seek` has since replaced, or that an earlier session of the same writer
  made, are a `scene` conflict too. (`world.restore` edits the world and doesn't replace it.)
- A revert writes scene files in canonical form (`world::format_scene`): a file with CRLF line
  endings or non-canonical layout is rewritten canonically without a spurious conflict.

### Changes

An entry joins the open change of its client unless one of these closed it first:

- the agent ticked a `work.plan` step (the step's text names the change);
- `history.snapshot`, `work.checkpoint` or `scene.save` ran;
- 3 seconds passed with no edit from that client;
- another client edited;
- the session ended.

An editor prompt is one change labelled `prompt: <first words>`: the recorder holds it for the
prompt's client (`Recorder::hold` and `release`), so every round's entries join it however long the
model takes, and an outside edit or another client's entry meanwhile is a change of its own. A
change's entries need not sit together in the log; readers group them by number. `history.label` names the calling
client's latest change in the session, open or closed, by appending a line of its own to the log
(`{"label": {"change": 4, "text": "…"}}`); the last such line wins (my call). It names the
client's change rather than the open one because an outside edit found just before the label
would otherwise take it. A change's label otherwise comes from its first command.

## Revert

`history.revert` takes an entry or a change, and reverses its edits on the project as it is now.
For each edit:

| Edit | Reverted when | Otherwise |
| --- | --- | --- |
| A field set | Its value now equals the entry's after | Conflict |
| An entity added | It still exists and no later entry changed it | Conflict |
| An entity removed | No entity has its ID now | Conflict |
| A file changed | The file now equals the entry's after | Merge (below), else conflict |

- The world's edits go where [Open worlds and scene files](#open-worlds-and-scene-files) says; a
  scene file is read, changed field by field and written in canonical form (a CRLF or
  non-canonical file is rewritten canonically without a spurious conflict).
- A revert that edits a scene's world skips the file edits of that scene file (its saves); an
  outside edit of a scene file whose world the same revert changes is a `scene` conflict, revert
  it on its own. A revert refuses to rewrite this session's open scene file while the world has
  unsaved edits (without them it writes the file and replaces the world, so a closed-scene revert
  can be reverted once that scene is open), a scene another live session has open (naming its
  session and client), a reverted open world that would not load, and paths under `.slash/`.
  `"entry": true` reverts one entry by an ID that is also its change's.
- A conflict names the later entries that touched the same thing: their IDs, clients and labels.
  With `"include_later": true`, those are reverted first, newest first, as one revert. A scanned
  outside edit is an ordinary entry, so a `file` conflict lists it and `include_later` reverts it;
  only the `scene` conflict for an outside edit of a scene file whose world the same revert
  changes, files and scenes that can't be read, and outside edits not yet scanned name no later
  entry.
- A revert is one entry (`reverts: [ids]`, newest first, the 64-hex IDs) and one undo step.
  Reverting a revert puts the change back. `undo` and `redo` entries carry `reverts` and
  `reapplies` as arrays too, so reverting a revert names the entries as well.
- `dry_run` returns what it would do and the conflicts; it succeeds when there are conflicts,
  listing them, and changes nothing.

### Merging

One module (`engine/history/src/merge.cpp`) merges three versions (base, mine, theirs), used by
revert and by shared history:

| Kind | Merges by |
| --- | --- |
| Scene and prefab files | Entity ID, then component, then field (JSON objects key by key, arrays whole) |
| Other `.json` files | JSON Pointer, objects key by key, arrays whole |
| Other text files | Lines (diff3); changes to different lines merge however close (unlike git); two insertions at one place conflict |
| Anything else | Whole file; a conflict when both changed it |

A file deleted on one side and changed on the other is a whole-file conflict, for every kind.
Binary files merge whole: any change on both sides is one whole-file conflict.

## Snapshots

- `history.snapshot {"label"}` records every tracked file (unchanged files reuse their objects),
  the open world even unsaved, and a frame drawn on the CPU (480 pixels wide, `"frame": false` to
  skip). Returns its ID.
- `history.restore {"snapshot"}` writes every tracked file back as it was (adding, changing and
  removing), and opens the snapshot's world. It is one entry and one undo step, so it can be
  reverted. `paths` limits it to some files; `dry_run` lists what would change.
- Hot reload reloads prefabs but not an open scene, so a session with a restored scene open would
  keep its old world and its next `scene.save` would write over the restore. A restore, a dry
  run included, therefore refuses (`-32005`, naming the session and its client) when another
  session has open a scene file it would write or remove: "close it there before restoring it".
  Scenes it leaves alone never block it.
- Checkpoints become snapshots. `work.checkpoint`, the automatic ones at `scene.save` and at a
  passing `test.run`, `work.checkpoints`, `work.compare` and `slash-cli work restore` keep
  working, reading the store. `work.max_mb` stops covering them.

## Shared history

`mode: "shared"` keeps the store in the project (`history/` by default), so whatever moves the
project moves it. Project files stay a working copy; the history carries what changed.

1. A session appends only to its own log, so syncing the store never conflicts.
2. On start and on each poll, the session reads other writers' new lines, in the order their
   views give (each entry's `seen` carried forward along its log, as above), and applies each
   to this machine's files and open world with the merge module.
3. An edit already present (the file or field equals its after) is marked applied.
4. Order decides, not values (my call). An entry whose view (its `seen` carried forward)
   covers the entry that last set a field or file applies over it, whatever the value now. Two
   entries that haven't seen each other and change the same thing conflict: each machine keeps
   its own value, and `history.conflicts` lists it.
5. `history.resolve {"conflict", "take": "mine" | "theirs" | <value>}` settles it, as an entry
   that has seen both sides, so it applies on every machine. Two resolutions made without seeing
   each other: the later by time, then by writer ID, wins everywhere, and the other is listed as
   superseded. Every machine ends with the same value whatever order logs arrive in.
6. Teams that also commit project files to git: after `git pull`, the files usually already hold
   teammates' edits and step 3 marks them applied. `slash-cli history resolve <file>` rebuilds a
   file git left in conflict from the merged history.
7. Shared stores are never thinned. `slash-cli history compact` (a person's command, never an
   agent's) drops values older than a date.

Paths in teammates' entries are checked like any command's: they must stay inside the project.

### History server (phase 6)

`slash-cli history serve --dir <folder>` serves a store as `slash-cli library serve` serves a
library, with a bearer token, answering `POST /v1/history/<op>`:

| Op | Body | Reply |
| --- | --- | --- |
| `heads` | `{}` | Each writer's line count |
| `lines` | `{"writer", "after", "limit"}` | Lines of one writer's log |
| `missing` | `{"objects": [hashes]}` | The hashes the server lacks |
| `put` | `{"writer", "lines", "objects"}` | Appends lines and stores objects |
| `object` | `{"hash"}` | One object |

`history::Remote` is one interface over a folder outside the project (a network share) and a
server, as `library::Team` is. With `server` set, sessions send their lines and objects as each
change closes and fetch others' on each poll, then apply them as in step 2. `history.sync` runs
both at once. A server that can't be reached is reported and work goes on locally.

As built in phase 6 ([history reference](reference/history.md#history-server-and-remote-sync)):

- **Two remotes, one protocol.** `open_folder_remote` serves a store folder outside the project
  (rejecting self-pointing stores), and `HttpRemote` calls `POST /v1/history/<op>` on
  `HistoryServer`. Both enforce strict writer/hash validation, SHA-256 verification on upload and
  download, and payload caps (`96 MiB` request limit), storing objects before appending lines.
- **Security.** `HistoryServer` rejects requests with an `Origin` header (`403`), checks bearer
  tokens in constant time (`401` with `WWW-Authenticate: Bearer`), generates a random 32-hex token
  when omitted, and serializes `put` with a mutex.
- **Non-fatal background sync with cooldown.** In shared mode with `history.server` set, change
  close (explicit or rollover) pushes and polling pulls before applying shared entries. Failures
  are non-fatal, surfaced in `history.status`'s `remote_error`, and back off (15 s, 30 s, 60 s).
  Background HTTP sync respects the session's `Network` capability; explicit `history.sync`
  bypasses the cooldown and fails cleanly when history is off, not shared, unset or unreachable.
- **CLI.** `slash-cli history serve --dir <folder> [--host <addr>] [--port <n>] [--token-env <var>]`
  mirrors `slash-cli library serve` and needs no project.

## Commands

All in a new `engine/history` module (`slash::history`), registered with the builtins.
`history.snapshot` and `history.restore` join `kCoreCommands`, so agents can undo big changes
without loading tools; the rest load with `tools_load`'s `history` group. The bench baseline is
updated for the two.

| Command | Does | Needs |
| --- | --- | --- |
| `history.log` | Changes newest first: ID, time, client, label, counts, entities and files touched. Filters: `client`, `entity`, `path`, `since`; `limit` (20), `before` to page | `read` |
| `history.show` | One change or entry: each field's and file's before and after, line diffs for text; `values: false` for paths only | `read` |
| `history.diff` | What differs between two snapshots or entries | `read` |
| `history.status` | Mode, writers, size, outside edits found, teammates' entries waiting, open conflicts | `read` |
| `history.label` | Names the calling client's latest change | `edit` |
| `history.revert` | Above | `edit`, `filesystem` |
| `history.snapshot` | Above | `edit` |
| `history.restore` | Above | `edit`, `filesystem` |
| `history.conflicts`, `history.resolve` | Shared conflicts | `read` / `edit`, `filesystem` |
| `history.sync` | Sends and fetches through the server | `network` |

`history.get` stays as it is (the session's undo and redo labels). `slash-cli history` gets
`log`, `show`, `snapshot`, `restore`, `resolve`, `compact` and `serve` (my call on how they meet
running sessions):

- `slash-cli history snapshot` records the files on disk only, with no world or frame, and names
  any running session that has unsaved edits.
- `slash-cli history restore` refuses while a session runs in the project, naming it, as
  `slash-cli work restore` does today; inside a session, `history.restore` does it.

Decisions taken building `slash-cli history` (phase 3):

- `slash-cli history snapshot` stores files only (no `world`, no `frame`) under the client
  `slash-cli`, and names the running sessions with unsaved edits, from their open-scene files,
  which gained `"unsaved"` (`OpenScene::unsaved`, `snapshot_files`'s `unsaved_elsewhere`).
- `slash-cli history restore` refuses while any session runs, naming it and its client, keeps a
  files-only `before restoring <label>` snapshot, then runs `history.restore` in a session of its
  own (the call writer, client `slash-cli`); the label is the restored snapshot's, else the name
  given. A snapshot's unsaved world is not kept by a terminal restore, which warns on stderr.
- `log` and `show` print the command's reply as JSON, as `slash-cli call` does; there is no text
  mode. `resolve`, `compact` and `serve` wait for the phases that need them and exit 2.
- A terminal restore refuses a dropped world (`/snapshot`), with or without `--path`: its world
  would open only in the restore's own session, which ends with the process. A running session
  restores it with `history.restore`.
- Failures keep the command's own code and `data`. One after the `before restoring` snapshot was
  kept names that snapshot in the message and in `data.kept`, so the project as it was can be
  found again.
- `history log --before <id>` pages back through changes, or through snapshots with
  `--snapshots`; an ID that names nothing is refused at `/before`.
- Snapshot labels are 1 to 200 characters everywhere, since `history.restore` names snapshots by
  label.

## Editor

A History tab beside Scenes and Assets (`engine/editor/src/history_panel.cpp`), built only from
the commands above:

- The feed: each change with its client's color, label, time and counts; teammates' with their
  machine's name. Click to open its entries and each field's before and after.
- A Revert button on each change and each entry. A conflict opens a list of what blocks it with
  "Revert those too".
- A Snapshot button with a label field, and a strip of snapshots with their frames and Restore.
- Conflicts in shared mode, each with Mine, Theirs and a field to type a value.

Undo and Redo stay as they are; each is also an entry, so the feed shows them.

As built in phase 4 ([editor reference](reference/editor.md#history)):

- **The details take the inspector's place.** A change's or snapshot's details show in the
  inspector column while the tab is shown, and leaving the tab gives the entity inspector back,
  so the list keeps the scene panel's full height.
- **Colors by client.** `editor`, `outside` and `slash-cli` have colors of their own; any other
  client gets one of eight by a hash of its name (FNV-1a), so an agent keeps its color from run
  to run with nothing stored.
- **Reverting through the command.** Revert buttons call `history.revert` through the editor's
  `run()`, as the command bar does. A conflict (-32005 with `data.conflicts`) lists what blocks
  it, offering Revert those too only when a conflict has later entries that `include_later`
  would take; any other refusal shows its message in red.
- **`history.show` names a snapshot.** It takes `snapshot` (named as `history.restore` names it)
  in place of `id` and, with `frame`, returns its picture as a PNG, so the tab shows snapshots
  with no command of its own. The tab keeps pictures in the session's assets as `made:` paths.
- **Snapshots are a second list.** Toggles switch the tab between the changes and the
  snapshots, rather than showing a strip under the feed. Each list has the column's full
  height.
- Teammates' machine names and shared mode's conflicts (Mine, Theirs, a typed value) (done in
  phase 5).

As built in phase 5 ([history reference](reference/history.md#shared-history)):

- **Machine names and teammate identity.** `machine.json` gained an optional `"name"` field
  (defaulting to the OS hostname when short and clean, else the 8-hex machine ID prefix), written
  as `machine_name` on a writer's first log entry. `history.status` returns both `machine` and
  `machine_id`, and `history.log`/`history.show` include `writer` and `machine`.
- **`take` vs `value` on `history.resolve`.** `take` accepts `"mine"`, `"theirs"` or a replacement
  value; `value` always treats its argument as a literal value, so string fields can resolve to
  `"mine"` or `"theirs"` unambiguously.
- **Open-scene edits preserved.** Shared sync and `history.resolve` merge clean teammate edits
  into an open unsaved scene and record conflicts for overlapping unsaved fields rather than
  clobbering local work.
- **Compaction rules.** `slash-cli history compact --before <date>` keeps objects referenced by any
  snapshot, any entry at or after `--before`, any open conflict, and the latest live version of
  each tracked file; it refuses while any session runs.
- **Dedicated `Conflicts` toggle row.** The editor's History tab places `Conflicts` on its own row
  below `Changes` / `Snapshots`, visible in shared mode or when conflicts exist, and detects
  teammates by writer machine ID.

## Phases

One roadmap item a PR, each with tests, `docs/reference/history.md` and an example
(`examples/project-history`) growing as it goes:

1. The store and recording (local): entries, changes, outside edits, `history.log`, `show`,
   `status`, `label`, and the `start` snapshot.
2. Revert and the merge module.
3. Snapshots and restore; checkpoints moved onto the store; `slash-cli history`.
4. The editor's History tab.
5. Shared history through files: applying teammates' entries, conflicts and `resolve`.
6. The history server, `history::Remote` and `history.sync`.

## Tests

- Recording: every builtin command that changes the world or a file makes exactly one entry with
  the right before and after values; reads make none; failed commands and dry runs make none.
- Revert: a change in the middle of ten, with and without conflicts, `include_later`, reverting
  a revert, a scene that isn't open.
- Store: a log cut mid-line, two writers appending at once, objects written by two processes.
- Shared: two project copies in temporary folders exchanging stores, merges of each file kind,
  conflicts and resolutions, the same result whatever order logs arrive in.
- Speed: 1,000 entries on a 1,000-entity scene, under 1 ms each on CI's runners.
- Server: a store served on `127.0.0.1` with a port the OS picks.

## Left to the builder

- The compression library, and how objects are packed if a project's object count gets large.
- How outside edits are found quickly in large projects (stat scans or the OS's file events).
- Where these items land in `docs/roadmap.md` (the editor milestone) and the row in
  `docs/design.md`.
