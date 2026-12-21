# Project history

Project history records every command that changes a project's scene or files, field by field and
file by file, so a person or an agent can see what changed, undo it later and share it with a
team. This page covers the local store, recording, outside edits and the commands agents read and
revert history with. The editor shows the same history in its
[History tab](editor.md#history). The full design (revert, snapshots, shared history and the
editor's History tab) is in [project-history.md](../project-history.md).

Status: current · Updated: 2026-12-21

## What is recorded

Every host that serves a project session opens a recorder unless `project.json`'s `history.mode`
is `"off"`: `slash-cli run`, `rpc`, `serve` and `call`, `slash-mcp`, and the editor server. For
each command that changed the world or a project file, the session appends one entry to its own
writer's log under its client (`claude-code`, `agent`, `editor` or `outside`):

- the time (UTC to the millisecond), the command and its short params;
- each changed entity's component and JSON Pointer with `before` and `after` values, and entities
  added or removed in full; a value whose compact JSON is over 4,096 bytes is stored as
  `{"$object": "<hash>"}`;
- each file it wrote or removed, by path and before and after content hashes;
- `seen`, for merging later: each other writer whose last entry moved since this writer's
  previous entry, with that entry's `n`. A writer's first entry since it opened names every
  writer it sees, and an entry for which none moved has no `seen`, so the full view at an entry
  is each writer's highest `n` carried forward along the log.

`slash-cli call` appends to one writer per machine and project, kept in
`.slash/history-state/call-writer.json` and held through `call-writer.lock` while a call runs (a
call that finds it held gets a writer of its own, so two processes never share a log); once its
log passes 1 MiB the next call starts a new one. A writer that reopens numbers on, keeps each
client's latest change for `history.label` and stays in its open change if its last entry is
under 3 seconds old, so a burst of calls from one agent is one change.

An entry's ID is the first 8 hex digits of the SHA-256 of its line, longer when another ID needs
it. Read-only commands, failed commands, dry runs, the editor's Play and Stop and commands while
the game plays write nothing, and neither do the sessions a command runs on its own (`test.run`'s
tests, previews, playtests, `style.mark`'s captures, the library's reviews). `undo` and `redo` are
entries carrying `reverts` or `reapplies`, arrays naming the entry each reverts or reapplies; a `history.restore` entry carries `restores`, naming the snapshot it put back. When `scene.open`, `scene.new` or `world.restore` throws away unsaved edits, a `dropped` line keeps the
world as an object. A batch with one of them records the files it writes (a `scene.save`, a
`storyboard.edit`) as its entry, without the world.

## Changes and labels

An entry joins its client's open change until the client edits after 3 seconds of quiet, another
client edits, `scene.save`, `work.checkpoint` or `work.plan` runs, or the session ends. An editor
prompt is one change labelled `prompt: <first words>`, whatever the quiet between its rounds; an
outside edit or another client's entry while it runs is a change of its own, and readers group a
change's entries by number wherever they are in the log. A change's
label is its last label line, else its first entry's command. `history.label` names the calling
client's latest change in this session, open or closed, by appending `{"label": {"change": <n>, "text": "…"}}` to its log; the last
label wins.

## Outside edits

Tracked files changed outside the engine (a text editor, git, Blender) are found before each
outermost command, history commands included, at most once a second; the run, edit and serve
loops' polling between ticks doesn't look. The machine's sessions share one index under the
project's `.slash/history-state/` and a lock file, so an edit is recorded once, in one entry under
the client `outside` and command `outside`. A look never waits for the lock: when another session
holds it, the look finds nothing and the next one, a second later, tries again. Paths matching
`history.ignore` and the store's own folder are never tracked, whoever writes them: a command's
writes there (a capture into `build/`) are left out of its entry, and an entry left with no files
and no change to the world isn't written.

A file is compared by its modification time and size first and by its bytes' hash only when
those differ, so a file saved unchanged records nothing. File times are coarse (Windows keeps
them to a tick of about 16 ms), so a second write of the same size in one tick keeps the time of
the first: as git does with racily clean files, the index keeps a file's time only when it is
older than the file system's clock at the look (the time of a file it makes and removes in
`.slash/history-state/`), and the next look reads a newer file's bytes again. A tool that sets a
file's time back to what it was hides its edit. Files the session writes itself, such as
`scene.save`'s scene, are recorded as that command's entry and never as outside edits. A missing
or damaged index is made again from the files as they are, with a warning: edits made outside the
engine since the last look are then not recorded. Files written while the editor plays its game
are found by the first look after it stops. When two sessions share a project, a file one of them
writes can, rarely, also be recorded by the other as an outside edit, if the other looks between
the write and its record.

## Settings

`project.json`'s `history` object, also on [project format](project-format.md):

| Key | Default | Meaning |
| --- | --- | --- |
| `mode` | `"local"` | `"local"`, `"shared"` or `"off"`; off opens no recorder and the history commands fail |
| `dir` | `.slash/history` local, `history` shared | Folder the store is kept in, relative to the project |
| `ignore` | `[".slash/", "build/", ".git/", "node_modules/"]` | Path prefixes never tracked, plus the store itself |
| `max_mb` | `1024` | Local only: the most the store should hold; not enforced yet (a later phase trims old values) |
| `server` | | A history server's URL (`http://` or `https://`) or a shared store folder outside the project |
| `token_env` | `"SLASH_HISTORY_TOKEN"` | The variable holding the server's token |

## Store

One format for both modes, append-only so any file sync merges two copies by taking both:

```text
<store>/
  format.json                     {"format": 1}
  objects/ab/cdef…                raw contents by SHA-256, with a codec byte: '0' raw bytes or
                                  'z' a zlib stream
  logs/<machine>/<session>.jsonl  one writer's entries, appended only, one JSON object a line
  snapshots/<id>.json             snapshot manifests; the first open writes the "start" snapshot,
                                  `Recorder::snapshot` the rest
```

A `Store` reads on from where it was: per log it keeps where the last whole line ended, the file's
size and time and the 64 bytes before that point, and hands the lines it reads to the change log
`history.status` and `history.log` share, the one parsed copy of the logs it keeps. Called again
with nothing new written, they stat each log and read, parse and copy nothing; after lines were
appended they take in just those, merged in once however many there are. A log that shrank, or
whose 64 bytes before that point changed, is read whole again, and when one was rewritten or
removed every log is. `writers`, the snapshot count and `bytes` (`history.status`) list a folder of
the store again only when its modification time moved, is within two seconds of the listing, or
the listing is 30 seconds old, and `bytes` takes the logs' sizes from the stats `history.status`
just made, since an append moves no folder's time. The limits of reading on:

- A log rewritten with the same 64 bytes before where it was read to is taken to have grown.
- A change that doesn't move its folder's time goes unseen until the folder's listing is 30 seconds
  old: on a file system whose clock is more than two seconds off the machine's or that doesn't move
  a folder's time when a file is added, after tools that set a folder's time back (`rsync -a`,
  `tar` or `unzip` over the store, `robocopy /DCOPY:T`), and for a manifest or object edited in
  place rather than renamed into place, as the store writes them.
- Network file systems' attribute caches (NFS's, SMB's 10-second ones) can hide another machine's
  append or new file for seconds.

The first open stores every tracked file for the `start` snapshot (saying so in the log when there
are over 1,000) before it takes the index lock, so other sessions keep recording meanwhile; it
then writes the manifest and the machine's index only if no other session wrote them first.

A snapshot's manifest extends `start`'s:

```json
{"id": "<64 hex>", "label": "before cleanup", "time": "2026-11-22T13:05:27.000Z",
 "writer": "m1/s1", "client": "claude-code",
 "files": {"notes.txt": "<hash>"}, "count": 1,
 "world": {"scene": "main.scene.json", "unsaved": false, "object": "<hash>"},
 "frame": {"object": "<hash>", "width": 480, "height": 270}}
```

`id` is the SHA-256 of the manifest's compact JSON written without `"id"`, so a snapshot's name
follows from its content (`start` keeps its own name and has no `count`). `files` maps each
tracked path to its object, up to 256 paths; past that it is `{"$object": hash}` of that map, and
`count` always says how many files there are. A manifest's list is stored only when `count` is over
256 and `files` is exactly one `$object` key, so a project file named `$object` in a small
snapshot is an ordinary file. `world` is the scene file the world was opened from or saved to
(`scene` is `""` for a world never saved to a file; `unsaved` says the world has edits the file
lacks), in the scene file's form, and `frame` a PNG, each null when the snapshot has none. A
checkpoint adds a `checkpoint` block; `extra` can add any key but the ones the snapshot writes
itself (`id`, `label`, `time`, `writer`, `client`, `files`, `count`, `world`, `frame`), and a bad
`extra` is refused before anything is written, as is a snapshot while the recorder is paused: a
refused snapshot records no entry, stores no object and writes no manifest.

`Recorder::snapshot` takes the index lock and holds it from the scan for outside edits until the
manifest is written, waiting for it where a command's scan never does. The outside edits land as
an `outside` entry before the snapshot, and no other session records or scans in between, so the
snapshot holds no bytes another session's entry could have explained. The lock keeps out
recorders, not editors: a file saved while the snapshot runs, after the scan looked at it, is kept
with its new bytes, and the next scan records the edit after the snapshot. Then it stores the
files whose index stamp changed, the world and the frame, writes the manifest and closes the open
change. `stored` counts the objects the store didn't hold before the call, the scan's included,
but not the files a missing index is made again from. A tracked file that can't be read fails the
snapshot (and `Recorder::tracked_hashes`), naming it; a file that has gone is skipped. A snapshot
that fails after its scan may leave the scan's `outside` entry and some objects (harmless, since
objects are named by their bytes); only a refused one leaves nothing. `tracked_hashes` also waits
for the index lock, and makes a missing index again from the files and saves it, as every read of
the index does.

A name given for a snapshot (`history::find_snapshot`) is its full ID, a unique hex prefix of 4 or
more digits (in either case), `start`, or an exact label (the newest wins), tried in that order: a
label that looks like hex (`cafe`, `2026`) is found only when no snapshot ID starts with it. A world
a session dropped (`Recorder::dropped`) is listed with the snapshots under its object's hash, as
`dropped: <scene>`, or `dropped: unsaved world` when the world had no file; the same world dropped
twice is listed once, at its newest time.

`history::plan_restore` turns a snapshot and the files now into the edits that put its files
back, sorted by path, optionally limited to some paths and folders (`d` and `d/` limit it to what
is under `d`, not to `dd`). Paths the history ignores (`Recorder::ignored`: the `ignore` folders
and the store's own folder, which in shared mode sits among the project's files) are left out,
whatever the snapshot lists. The edit's `before` is the file as `read_now` returns it, for every
path planned, so undoing a restore puts back exactly what was there.
`restore_path_problem` refuses an empty path, an absolute one (`/x`, `\x`, `C:x`), one with a `..`
segment, one under `.slash/` (in any case), one with a name ending in `.` or a space (Windows drops
those, so `.slash./x` would reach `.slash/`), and one that is not a project path: it must be
relative, with `/` between names and no empty or `.` segments, no `\` and no `:`; one trailing `/`
is allowed. `plan_restore` runs it on every path in the snapshot's own `files` and fails, naming
the path, when the snapshot lists one it refuses, or when a `files` value is not a hash string.

An object's name is the SHA-256 of its raw bytes whatever its codec. Its first byte is the codec:
`'0'` is followed by the raw bytes, and `'z'` by the raw size (8 bytes, little-endian) and a zlib
stream of them. `'z'` is used for objects up to 64 MiB when it is at least 10% smaller than the
raw bytes; empty, incompressible and larger objects keep `'0'`. An object over 64 KiB is
compressed only if its first 64 KiB are, so a large image or sound isn't deflated for nothing. Reading inflates into exactly the
declared size, so a damaged or hostile object can't grow past it, and every read checks the bytes
hash to the object's name, failing when the file is damaged or its codec is unknown.

A reader skips a last line without a newline or that isn't JSON. Each machine's ID (16 hex
digits) lives in `machine.json` in `SLASH_HOME`, else `~/.slash` (`%USERPROFILE%\.slash` on
Windows). It is made once under a lock file and read without one after, so a host whose sandbox
lets it read but not write the home folder still finds it. Where the home folder can't be read or
written at all, the project keeps its own ID in `.slash/history-state/machine.json`, with a log line
saying so, and history still records. A session ID is the work journal's or the UTC start time
plus a random suffix (`20261122-130500-4f2a`). Tests set `SLASH_HOME` to a folder in the build
tree, so they never write the person's own `~/.slash`.

Each session with a recorder publishes the scene it has open in
`.slash/history-state/open/<session>.json`, holding its client, process ID, the scene's project
path (an empty scene for an unsaved world) and `unsaved`, whether its world holds edits no file
has. It is written atomically when the session starts, when its client names itself, and after
each command that leaves another scene open or changes whether the world is saved (a dry run or a
failed command never shows the scene it tried), and removed when the history recorder closes.
An editor working through the session doesn't change the client it names. Readers skip files
that don't parse or whose process is gone.

## Commands

The eleven commands are served like every other command; full params and examples are in
[commands.md](commands.md#history). Every one calls `maybe_scan()` first and fails with "history is
off for this session" when the session has no recorder.

| Command | Does | Needs |
| --- | --- | --- |
| [`history.log`](commands.md#historylog) | Changes newest first, with ID, time, until, client, `writer`, `machine`, label, entry and entity counts, and up to 20 entities and files. Filters: `client`, `entity`, `path`, `since`; pages with `limit` (20) and `before`. `snapshots: true` lists snapshots and dropped worlds instead | `read` |
| [`history.show`](commands.md#historyshow) | One change or entry by a unique prefix of 4 or more hex digits: the change summary (including `writer` and `machine`), and each entry's command, params, world change and each file's line diff with its before and after sizes (`full: true` adds the text of a side that is small UTF-8 text). `values: false` leaves `$object` references and lists file paths only. Or a snapshot (`snapshot`): its `history.log` item and first 100 paths, and with `frame: true` its picture as `png` | `read` |
| [`history.diff`](commands.md#historydiff) | What differs between two snapshots (or a snapshot and now), or sums the entries between two entries or changes; `values` gives each changed pointer's before and after | `read` |
| [`history.status`](commands.md#historystatus) | Mode, folder, `machine`, `machine_id`, writers, changes, entries, snapshots, bytes, `teammates_waiting`, `open_conflicts`, `remote`, `remote_error`, `last_sync` and the open change (`id`, `label`, `entries`) or null | `read` |
| [`history.label`](commands.md#historylabel) | Names the calling client's latest change in this session (1 to 200 characters); fails when the client has recorded nothing in this session | `edit` |
| [`history.snapshot`](commands.md#historysnapshot) | Keeps the project (tracked files, the open world even when unsaved, and a frame fitting 480x480 px unless `frame` is false) under a 1 to 200 character `label`; refused inside a batch | `edit` |
| [`history.restore`](commands.md#historyrestore) | Puts a snapshot (or a dropped world) back, its files and its world, as one entry and one undo step; `paths` limits it to some files; refused while another session has open a scene it would write | `edit`, `filesystem` |
| [`history.revert`](commands.md#historyrevert) | Reverses a change or entry on the project as it is now, as one undo step; refuses with conflicts and the later entries that block them (`include_later` reverts those first); `dry_run` reports what it would do | `edit`, `filesystem` |
| [`history.conflicts`](commands.md#historyconflicts) | Lists open shared-history conflicts and superseded resolutions (empty in local mode; fails with `"history is off for this session"` when history is off) | `read` |
| [`history.resolve`](commands.md#historyresolve) | Resolves an open shared-history conflict with `take` (`"mine"`, `"theirs"`, or replacement value) or explicit literal `value`, recording a resolution entry covering both sides | `edit`, `filesystem` |
| [`history.sync`](commands.md#historysync) | Pushes local shared-history entries and pulls teammates' entries from `history.server`, applies them to disk and the open scene, bypasses background cooldown, and clears `remote_error` on success | `read`, `filesystem`, `network` |

`history.show`'s `diff` is a unified diff with 3 lines of context over text, else `"binary"`
(when a side has a NUL byte or isn't UTF-8) or `"too_large"` (a side over 256 KiB). A stored
`{"$object": h}` value is read back under `values: true` and, when its JSON is over 4,096 bytes,
cut to 4,096 bytes with `"…(<n> bytes)"` at the end, where `n` is its full JSON size. An unknown or
ambiguous ID fails with code `-32002`, listing up to 5 matching IDs. A file side is never put in
the reply unless `full` asks and it is text, so a recorded image or model costs two numbers; a
`$object` value or file whose stored bytes are gone shows as `{"missing": "<hash>"}` or
`"diff": "missing"` and the rest of the change still reads. In `slash-cli call`,
`history.status`'s `open_change` is the call writer's change while its last entry is under 3
seconds old, and `history.label` names the calling client's latest change in the call writer.

## Snapshots

`history.snapshot` keeps the whole project in the store (`Recorder::snapshot`; the manifest is
described under [Store](#store)). It is a read command that needs the `edit` capability, because it
writes only to the store: it makes no entry, no undo step and no project file, and takes no
`dry_run`. It first records waiting outside edits as an `outside` entry, so the snapshot holds no
bytes an entry doesn't explain, then closes the open change, so the next edit starts a new one.
The world is recorded, as it is now, when a scene is open or the world has edits: its scene path
(`""` for an unsaved world), whether it has edits the file lacks, and its scene-file form. A
session with neither (no scene, no edits) keeps files only, so a restore leaves the world another
session has open alone. The frame is the world drawn on the CPU with `canvas::capture`, scaled
down to fit a 480 by 480 px box with its aspect ratio kept (`draw_thumbnail`, which checkpoints
use too); when it can't
be drawn, the snapshot is kept with `frame: null` and a warning is logged. A snapshot is refused
inside a `batch`, while the editor plays and when history is off.

`history.log` with `snapshots: true` lists snapshots and the worlds sessions dropped, newest first,
in place of changes; a dropped world is listed as `dropped: <scene>` with `dropped: true`. It pages
as changes do: `limit` and `since` narrow it, and when `more` is true, `next` is the short ID of the
last snapshot listed, to pass as `before`.

`history.show` with `snapshot` (named as `history.restore` names it) gives one of them: its
`history.log` item, its first 100 file paths and their count, and with `frame: true` its picture as
a base64 PNG `png` with `frame.width` and `frame.height`, so an agent or the editor sees what a
snapshot held before restoring it. A frame whose object is gone from the store reports
`frame: {"missing": "<hash>"}`; files-only snapshots and dropped worlds report no frame.

## Checkpoints

A journaled session's [checkpoints](watching-agents.md#checkpoints) are snapshots. Its
`scene.save`s, passing `test.run`s and `work.checkpoint` calls take one through
`Recorder::snapshot`, whose manifest gets a `checkpoint` block: `{"session", "n", "reason",
"label", "line", "files", "removed", "entries"}`. `n` is one more than the highest `n` among the
session's checkpoints; `files` and `removed` are the paths the session's entries wrote since its
previous checkpoint, read from the logs of every writer of that session ID on any machine and
merged with each machine's lines kept in log order (the next taken is the earliest by time among those whose writer had seen only lines already merged, by their `seen`, so an edit made after seeing another machine's comes after it whatever the clocks say); `line` is the work journal's line; `entries` is
`{"<machine>": n}`, each machine's last log line then, where the next "since" starts. The
snapshot's label is `checkpoint <n> of <session ID>: <label or reason>`, cut to 200 characters.
Checkpoints are listed from the snapshots' manifests alone (`list_snapshots(store, false)` leaves
the logs unread), once per command, and the open journal remembers its last one, so an automatic
checkpoint lists nothing after the first. With history off or no recorder none is taken, and
`work.checkpoint` is refused inside a batch. `work.compare` is `history.diff` of two of them, and
`slash-cli work restore` first tries `history.restore` with `dry_run`, then keeps a files-only
`restore` checkpoint, then calls `history.restore` with the session's paths.

## Restore

`history.restore` puts a snapshot back (`snapshot`: its full ID, a unique hex prefix of 4 or more
digits, `start`, or an exact label, where the newest snapshot with that label wins; a dropped
world, listed by `history.log` with `snapshots`, is named the same way). It is an `edit` command
that needs `filesystem`, runs only as the outermost command (not inside a `batch`) and is refused
while the editor plays. A restore is one history entry with `restores` (the snapshot's full ID)
and one undo step, so `history.revert` of the entry or `undo` puts the project back.

- **Files.** Every tracked file that differs from the snapshot is written back, added again or
  removed, as the snapshot had it, byte for byte; paths the history leaves out (its `ignore`
  folders and the store's own) are left alone. `paths` (1 to 1,000 files or folders; an empty
  list fails, as it would otherwise mean everything) limits it; a path that is absolute, has a
  `..` segment, sits under `.slash/` or is not a project path fails with `-32002` at
  `/paths/<i>`. The writes are staged like any command's, so the recorder
  already knows them: another session's next look finds no outside edit.
- **World.** Without `paths`, a snapshot that holds a world opens it: the scene path and the
  unsaved flag come back with the entities, loaded on a scratch world that reads prefabs through
  the staged files, so a prefab the same restore writes is the one the world uses. With `paths`,
  or with a files-only snapshot, the world is reloaded from the restored file only when the
  restore writes the open scene's file; a restore that removes it leaves the world and marks it
  unsaved; any other restore leaves the world alone. A dropped world opens unsaved under the
  scene it was dropped from and writes no file (`paths` fails with `-32002` at `/paths`). The
  scene path a snapshot's world names (a manifest from a teammate or written by hand) must be a
  `.scene.json` file the history can restore, not one under `.slash/`, in an ignored folder or in
  the store's own folder (a shared store's `history/`): otherwise the restore
  fails with `-32002` at `/snapshot`, so the next `scene.save` can't write somewhere else.
- **Undo.** Every undo step knows where the session was before it: its scene path and unsaved
  flag. Undoing a step that opened a world (a restore) goes back there exactly, and redo goes
  back to where the session was when the undo ran; a merged step (the editor merges a prompt's
  steps) takes the place from its first step, so undoing a prompt that edited a new world and then
  restored a scene returns to the world before the prompt, not to a world that believes it is the
  restored scene (whose file the next `scene.save` would overwrite). A
  step that opened no world keeps the scene path and marks the world unsaved. When the step goes
  to another scene, undo and redo record their entry as the restore does: under the scene
  entered, its diff starting from that scene's file as it was before the step's own file writes
  (nothing for an unsaved world), with the unsaved world they leave as a `dropped` line (none
  when that world equals its scene file), and the unsaved world's own drafts can be reverted
  again once undo brings it back.
- **Dropped worlds.** The unsaved world a restore replaces is written as a `dropped` line when
  the restore switches scenes, and also when it opens a saved world together with that scene's
  file, so `history.restore` can reopen it either way. A restore that opens a world always
  records its world diff in its entry: from the scene file as it was when it switches scenes,
  else from the world it replaces, which keeps the edits.
- **Other sessions.** Hot reload reloads prefabs, not an open scene, so a session with a restored
  scene open would keep its old world, and its next `scene.save` would write over the restore. A
  restore therefore refuses, a dry run too, with `-32005` and `{"scene", "session", "client"}` in
  `data` when another live session has open a scene file the restore writes or removes: close it
  there before restoring it. Scenes the restore leaves alone never block it.

The reply is `{"snapshot", "label", "files": {"written", "removed", "paths"}, "world"}`, with
`paths` cut to the first 50 and `world` null when the world is left alone, else `{"scene",
"unsaved", "reopened"}`. A dry run returns the same reply and changes nothing. An unknown name
fails with `-32001` and a "did you mean" over the labels, and a prefix several snapshots share
with `-32002`, listing up to 5 of them.

## Diff

`history.diff` compares two snapshots or two history entries/changes (`from` and `to`). `from` is
resolved as a snapshot name first (full ID, unique hex prefix of 4 or more digits, `start` or
exact label, newest label wins), then as a change or entry ID (any unique prefix of 4 or more hex
digits): a hex-looking label resolves as a snapshot before entry IDs, and a prefix that matches
both a snapshot ID and a change or entry fails with `-32002`, listing both. A name that matches
no snapshot, change or entry fails with `-32001` at its pointer ("no snapshot, change or entry is
named or numbered ..."), with "did you mean" over the labels when one is close; an ambiguous
prefix stays `-32002`, listing up to 5 matches. `to` is the other side of the same kind; a
snapshot's missing `to` means the project now (`tracked_hashes(false)` and the open world,
reported as `"now"`), and `"to": "now"` is accepted for snapshots too. A snapshot labelled `now`
can't be named as `to`, because `"to": "now"` always means the project now. An entry's missing
`to` means the newest entry, and `"now"` is refused for entries with `-32002` at `/to`. A change
ID as `from` starts after the whole change. Mixing a snapshot and an entry fails with `-32002` at
`/to`, with "compare a snapshot with a snapshot, or an entry with an entry"; an entry older than
`from` also fails with `-32002` at `/to`.

Two snapshots compare their file maps: paths only in `to` are `added`, paths only in `from` are
`removed`, and paths whose hashes differ are `changed`, each with `"+a -b"` line counts counted as
multisets of lines by `history::line_counts`, or `"binary"` or `"too_large"` when either side is
not diffable text (a NUL byte or invalid UTF-8, or over 256 KiB), or `"missing"` when an object
is gone from the store. Only the first 100 changed paths (sorted) are read and counted; the rest
count only toward `counts.changed`. `counts` gives each list's total, as every list is cut to 100
items (`kDiffListLimit`). `world` gives each side's `{"scene", "unsaved"}` or null, with
`"missing"` when its world object is gone (and no `entities`); when both have a world and differ,
`entities` has the same scene shape as an entry range's scene below, with no field values and
prefab instances compared by their overrides (the prefab file shows under `files`). A component
that only one side's entity has is listed as `[""]`, never as an empty pointer list. A snapshot
whose stored file list object (a snapshot with more than 256 files keeps its list in an object)
is missing fails the diff. A side that is a dropped world holds no files (Decision 7), so `files`
is `null` and only the worlds are compared. `values` applies to entry ranges only.

Two entries or changes sum the entries after `from` through `to` in `history::ordered_entries`
order (a change ID's entries all belong to it). Each file keeps its first `before` and last
`after` (only the first 100 changed paths are read and counted, as for snapshots). Per entity the
net existence is from whether it existed before the range (its first event is a removal or field
change, not an addition) to whether it exists after (its last event is an addition or field
change): an entity added and destroyed within the range cancels; one that existed before and is
gone after is `removed`; one added and still there is `added` and lists no `changed` pointers
(nor do `removed` ones); one that existed at both ends is `changed`. An entity that existed at
both ends is compared per component: per `(scene, entity, component)`, its events in entry order
are each field change in `world.changed`, plus for an entity removed with form F a whole-component
event `("", F[C], absent)` for each component C in F, and for an entity added with form F
`("", absent, F[C])`. The entity's own keys besides its components (such as `extends`) are the
pseudo-component `$entity`, as the recorder diffs them, with an event per key at `/<key>`. Two
partial views are built: rolling the events back in reverse order with
each `before` gives the `from` view, and forward with each `after` gives the `to` view. An event
at pointer p applies inside the view's key that is p or an ancestor of p (setting that path, or
removing it when the value is absent); otherwise it drops keys under p and sets p. The keys of
both views, with any key that has an ancestor among them dropped, are compared: equal values
report nothing; the empty pointer with one side absent reports the component added or removed;
two objects are diffed key by key, recursing into objects and reporting each differing leaf
(arrays and scalars are leaves); anything else reports its pointer. An entity whose components
all report nothing is left out. Values may be `$object` references: two references are equal when
their hashes match, and a reference is resolved only when patching into it, comparing it with an
inline value, or diffing inside it. If an object a component needs is missing from the store, the
entity is reported as `{"missing": "<hash>"}` in place of its components (the first missing hash),
with no pointers made up for it. Entry ranges sum the recorded edits per scene key, so `scene.new`
or `scene.open` throwing away an unsaved world (a `dropped` line, not an entry) is not seen;
comparing that dropped world as a snapshot shows what was lost. The reply has `from`, `to`,
`entries` (how many entries were summed), `files` as above, `scenes`, and `scene_count` (the total
number of scenes with changes). Each scene has `counts` of its entity totals (`added`, `removed`,
`changed`), `added` and `removed` entity ID lists, and `changed` by entity, component and pointer
list; the unsaved world is keyed `""` and an entity may also be listed under the scene it was
saved as. With `values: true`, a component's pointer list becomes an object mapping each pointer
to `[before, after]`, with `$object` values resolved and cut to 4,096 bytes as `history.show` does
(null for a side that doesn't exist; a missing object makes the entity `{"missing": "<hash>"}`).
Every list and map in the reply is cut to 100 items, with `counts` or `scene_count` giving the
totals: at most 100 scenes (by path), 100 entities per list or `changed` map (in ID order), 100
components per entity and 100 pointers per component. Like the other history commands it fails
with "history is off for this session" without a recorder.

## Revert

`history.revert` takes a change's or entry's ID (any unique prefix of 4 or more hex digits; a
change's ID reverts every entry of the change; `"entry": true` takes the ID as one entry's, for the
first entry of a change, whose ID is also the change's) and reverses its edits on the project as it is now,
as one undo step. It plans from what the project holds now:

- a field set reverts when its value now equals the entry's after, and becomes its before;
- an added entity reverts when it still exists as added, and is removed; a removed entity reverts
  when no entity has its ID, and is put back;
- a file reverts when its bytes hash to the entry's after (or both are absent); otherwise it is
  merged three ways with the version before and after the entry (see
  [Merging](../project-history.md#merging)): `.scene.json` and `.prefab.json` files by entity,
  component and JSON Pointer, other JSON by pointer, text by lines, anything else whole; a
  conflict keeps the file as it is now.

A field's or entity's world edit goes to this session's open world when the entry's scene is the
scene this session has open (`""` for an unsaved world), restored in memory with its links and
undoable; it goes to the scene file otherwise, read from disk and written in canonical form
(`world::format_scene`, so CRLF line endings and non-canonical layout are normalized). A revert
that changes a scene's world skips the file edits of that scene file (its saves), except those of
a `history.restore` entry, which wrote the file apart from the world: a restore's edit of a scene
file is reverted as a file when the restore's own world edits revert and the file, as this revert
has planned it so far (newest entries first, so a restore and one after it that wrote the same
file revert together), still holds what the restore wrote. Reverting then puts back both the
world edits and the file. Once a later save, an outside edit or another entry not in the revert
took the file over, the file edit is a save again: the world edits revert, the world stays
unsaved and the next save writes the file. A world edit that conflicts leaves the file alone, so
a dry run reports the conflict. The open world is marked saved only when it equals the file the
revert leaves, and unsaved when it doesn't, even if the revert left the world itself as it was.
A scene that isn't open is put back once: when its world edits and a restore's edit of its file
would leave it the same, the file edit writes it; when they differ (edits older than the restore
revert along with it, or the restore went over unsaved edits since left), only an open scene can
take both, so the revert is a `scene` conflict on the restore entry: open the scene and revert
again. A restore that opened a saved world with its own scene file records that world's
diff too, so its entry reverts edit by edit like any other and `history.log` with `entity` finds
it. Edits that no entry records (such as those a batch that opens a scene and then edits it
leaves unsaved) are never touched: a revert changes only what its entries name, so they stay in
the world and the world stays unsaved.

A redo of a restore is reverted as an edit: its file write counts as a save. File edits are
staged through the session and recorded for undo, and a merged `.scene.json` or `.prefab.json`
is formatted canonically too.

When an edit can't be reverted, the command fails with code `-32005` and `{"conflicts": [...]}`
in `data`; nothing is written. Each conflict has `entry` (short ID), `kind` (`field`, `added`,
`removed`, `file`, `missing` or `scene`) and the non-empty fields of the conflict: `scene`, `id`,
`component`, `pointer`, `path`, `expected`, `now` (large values cut to 4,096 bytes for display),
`at` (the merge conflict's place: a JSON Pointer, `"lines 2-2"` or `""`), and `later`: the later
entries not in the revert that touched the same thing, newest first, each as `{"id", "client",
"label"}`. With `"include_later": true`, the later entries named by conflicts are reverted first,
newest first, as one revert, until no conflict remains (at most 1,000 entries). Conflicts from
a scanned outside edit of a file are ordinary entries, so a `file` conflict lists them in `later`
and `include_later` reverts them. Only the `scene` conflicts (an outside edit of a scene file
whose world the same revert changes, and a closed scene a restore and world edits would put back
differently), files and scenes that can't be read, and outside edits not yet scanned name no
later entry.

A dry run returns the same reply and, when it found conflicts, adds `"conflicts"` to the result
instead of failing; it changes nothing. The reply is `{"reverted": [short entry IDs, newest
first], "scenes": [scene paths changed, "" for the open unsaved world], "files": [other project
paths written or removed]}`. The revert is recorded as one history entry with `reverts` naming the
reverted entries in full, newest first; reverting a revert puts the change back, and `undo` puts
the project back where it was before the revert.

Before planning, entries by other writers whose world is unsaved (scene `""`) are treated as
another session's unsaved world, so they never block this session's unsaved edits and can't be
reverted here (a `scene` conflict if targeted). The command refuses, changing nothing, when:

- a scene the revert touches (other than this session's open scene) is open in another live
  session: `-32005` with `{"scene", "session", "client"}` in `data`, naming the session and client
  in the message; a dry run refuses the same way;
- the revert would delete this session's open scene file: `-32005`, "the scene this session has open
  reverts through its world edits; revert the change that made them";
- the revert would write this session's open scene file as a file edit (reverting a revert of a
  closed scene, after opening that scene), with no world revert of that scene in the same
  revert, while the world has unsaved edits: `-32005`, "this
  session has unsaved edits to <scene>, which this revert rewrites; save or reopen it first"; or
  after an earlier command in the same batch changed the world or files: `-32005`, "an earlier
  command in this call changed the project; a revert that rewrites <scene> must run on its own".
  With no unsaved edits (the world equals its file) the
  revert writes the file and replaces the open world with it, as one undo step, and refuses like
  any other scene when another live session has that scene open;
- it follows a command that replaced the world earlier in the same batch (`scene.new`,
  `scene.open`, `replay.run` or `replay.seek`): `-32005`, "history.revert can't follow a command
  that replaced the world in the same batch; run it on its own". A dry run refuses the same way;
- a planned file or scene path is under `.slash/`: `-32002`;
- the reverted open world would not load (for example an entity that extends a prefab since
  deleted): `-32005`, "the reverted world would not load: ...", with `{"scene"}` in `data`;
  a dry run fails the same way.

Reverting edits made before a session's first save (scene `""`) works only while that world is
still the unsaved one this session has open; once the scene is saved or another scene is opened,
the entry is a `scene` conflict, as is an entry this session made in an unsaved world that
`scene.new`, `scene.open`, `replay.run` or `replay.seek` has since replaced, or that an earlier
session of the same writer made (`world.restore` edits the world and doesn't replace it). Changes to different lines of a text file merge however close
(unlike git), two insertions at the same place conflict, and a file deleted on one side and
changed on the other is a whole-file conflict.

## Shared history

With `"mode": "shared"` in `project.json`'s `history` object, the store lives in `history/` inside
the project so plain file sync (git, a sync service or a network share) merges two machines' stores
by keeping every writer's append-only log and content-addressed objects. Machine-local state
(`.slash/history-state/shared.json`) tracks each writer's applied entry count, the last causal
setter per resource, open conflicts and superseded resolutions, guarded under the same `index.lock`
as the file index.

- **Causal ordering:** readers reconstruct each entry's full causal view by carrying forward every
  writer's highest seen `n` along its log. Unapplied entries from other writers are ordered
  topologically by their causal views (breaking ties by `(time, writer, n)`), skipping teammates'
  `draft` world edits while applying their saved `files` entries (including `scene.save`).
- **Step 3 — idempotency:** if a file on disk (or a parsed JSON pointer) already holds an entry's
  `after` value (for example after both machines ran `git pull`), the entry is marked applied and
  its `last_set` updated without writing.
- **Step 4 — order decides, else 3-way merge:** an entry whose causal view covers the resource's
  `last_set` applies its `after` over the current value regardless of values. Two concurrent
  entries merge three ways with `history::merge_files`: non-overlapping edits apply cleanly, while
  overlapping edits keep the local value and record a conflict for `history.conflicts`. JSON/scene
  entries attribute `last_set` per JSON Pointer so concurrent edits to different fields never block
  each other.
- **Resolution replay and tie-breaking:** `history.resolve` records a resolution entry carrying
  `resolves` and a `seen_override` covering both conflicting entries, so it overrides both sides on
  every machine. Two concurrent resolutions for the same conflict tie-break deterministically by
  `(time, writer)` (the later wins everywhere; the loser is recorded in `superseded`).
- **Startup and polling:** when a session opens a `shared` recorder, it scans for outside edits
  before applying waiting teammate entries. Later polls (`maybe_scan` / `require_recorder`, at most
  once a second with a non-blocking lock) apply newly arrived entries on the fast path.
- **Open-scene sync:** when an applied teammate `scene.save` updates the session's open scene, a
  clean world reloads; a world with unsaved edits merges the clean field changes in place and records
  a conflict for any field with conflicting unsaved local edits, preserving unsaved local work.
- **Machine names:** `machine.json` stores an optional `"name"` field (defaulting to the OS
  hostname when short and clean, otherwise the 8-hex machine ID prefix), written once as
  `machine_name` on a writer's first log entry and surfaced as `machine` in `history.log`,
  `history.show` and `history.status` (alongside `machine_id`). Note that OS hostnames are written
  to shared logs by default when clean; set `"name"` in `machine.json` to override it.

## History server and remote sync

When `history.mode` is `"shared"` and `history.server` is set, sessions sync through
`history::Remote` (`slash/history/remote.hpp`), a single interface with two backends chosen by
`open_remote`:

- **`FolderRemote` (`open_folder_remote`)** operates directly on a store folder outside the project
  (such as a network share) and refuses self-pointing stores.
- **`HttpRemote`** talks to `history::HistoryServer` (`slash/history/server.hpp`) over HTTP/HTTPS
  using `POST /v1/history/<op>` with retries and TLS CA bundle setup (Emscripten builds provide
  stubs).

The server answers five operations, storing objects before appending lines so readers never see a
line pointing to a missing object:

| Op | Request body | Reply |
| --- | --- | --- |
| `heads` | `{}` | `{"heads": {"<machine>/<session>": <line_count>}}` |
| `lines` | `{"writer", "after", "limit"}` | `{"writer", "lines": [...], "total", "more"}` |
| `missing` | `{"objects": ["<64-hex>"]}` | `{"missing": ["<64-hex>"]}` |
| `put` | `{"writer", "lines": [...], "objects": {"<64-hex>": "<base64>"}}` | `{"appended", "stored", "total"}` |
| `object` | `{"hash": "<64-hex>"}` | `{"hash", "data": "<base64>"}` |

`heads` counts JSONL lines (not entry `n`) so `label` and `dropped` lines sync accurately. Both
ends validate writer components (`[A-Za-z0-9._-]`, no `..`, `/` or `\`) and 64-hex lowercase hashes,
verify `sha256_hex(decoded) == hash` on upload and download, and enforce payload caps (up to
96 MiB per request, 64 MiB per object, 500 lines and 512 objects per request). `HistoryServer`
rejects requests carrying an `Origin` header with `403`, compares bearer tokens in constant time
(`401` with `WWW-Authenticate: Bearer` on mismatch), generates a random 32-hex token if none is
given, and serializes `put` with a mutex.

`sync_with_remote` pushes unsent lines and missing objects (retrying on `409 Conflict` without
duplicating lines) and pulls new lines and missing objects (tolerating compacted intermediate
objects, and aborting before appending lines if an object fails or corrupts). It never holds
`index.lock` across remote calls.

- **Background sync.** On change close (explicit `close_change()` or rollover inside
  `record_entry()`), a shared recorder pushes in the background; on poll (`maybe_apply_shared`),
  it pulls before applying shared entries. Failures are non-fatal, recorded in
  `history.status["remote_error"]`, and trigger a cooldown ladder (15 s, 30 s, 60 s) so offline
  work continues without stalling. Background HTTP sync runs only when the session holds the
  `Network` capability; folder remotes are unaffected.
- **Explicit sync.** [`history.sync`](commands.md#historysync) pushes, pulls and applies shared
  entries to disk and the open scene, bypassing the cooldown and clearing `remote_error` on
  success. It fails with `-32002` when history is off, not `"shared"`, or `history.server` is
  unset, and returns an error when the remote cannot be reached.
- **Server CLI.** `slash-cli history serve --dir <folder> [--host <addr>] [--port <n>] [--token-env <var>]`
  creates the store if missing, reads the bearer token from `--token`, then `--token-env` (default
  `SLASH_HISTORY_TOKEN`), else generates a random token, and prints one JSON line to stdout until
  stopped with Ctrl+C or `SIGTERM`. See [cli.md](cli.md#history).

## From a terminal

`slash-cli history` is the history from a shell, with no agent running ([cli](cli.md#history)).
`log` and `show` print `history.log`'s and `history.show`'s replies. `snapshot "<label>"` keeps
every tracked file as a snapshot for the client `slash-cli`, with no world and no frame (a
terminal holds no world), and names the running sessions whose worlds hold edits no file has
(`unsaved_elsewhere`, from the `unsaved` flag of their open-scene files), which the snapshot can't
keep. `restore <snapshot>` refuses (`-32005`, naming the session and its client) while any other
session runs in the project, and refuses a dropped world (`-32002` at `/snapshot`: a dropped world
has no files, and a terminal's session ends with the command, so only a running session can keep it
open with `history.restore`), both before keeping anything. Otherwise it keeps the project as it is
as a files-only snapshot labelled `before restoring <label>` (cut to 200 characters) and runs `history.restore` in a session
of its own, so the reply is `history.restore`'s plus `kept`, the short ID of that snapshot, and its
entry is recorded under the client `slash-cli`. A failure is the failing command's own code and
`data`; one after the snapshot was kept names it in the message and `data.kept`. `--dry-run` keeps
nothing and prints the session's dry-run wrapper around `history.restore`'s reply. A snapshot's
unsaved world isn't kept by a terminal restore: only its files are put back, and the command warns
on stderr that the entry records a world nothing keeps. `log` takes `--before <id>` to page past its
`next`. `snapshot_files` and `restore_project` (`slash/command/history.hpp`) are what it calls.
For shared projects, `slash-cli history resolve <file>` rebuilds a file cleanly from the merged
history store (ignoring git conflict markers in the working copy), and
`slash-cli history compact --before <date>` trims old unreferenced intermediate objects while
keeping snapshots, entries at or after `<date>`, open conflicts and each tracked file's latest
version. On a shared store, have teammates sync before running `compact` so older intermediate
objects are only removed once everyone has caught up (offline teammates still skip missing
intermediate objects when a later live entry covers them).

## Example

[examples/project-history](../../examples/project-history/) opens a two-entity project, creates a
crate and moves and turns it, then an outside edit changes a text file, and prints `history.log`,
`history.show` of the newest change (the outside edit) and `history.status`. It then moves the
crate twice in separate changes: reverting the first move fails with a conflict naming the second,
`include_later` reverts both moves, and reverting that revert puts both back. It then keeps a snapshot, makes a bad
edit of the crate and of a text file, prints `history.diff` from the snapshot to now, and restores
the snapshot as one undo step, which `undo` takes back. Last it ends the session and does what
`slash-cli history snapshot` and `restore` do from a terminal: `snapshot_files` keeps the files,
a file is changed and `restore_project` puts the snapshot back, keeping what it replaced. It then
runs two `mode: "shared"` project copies (`desk-a` and `desk-b`) through non-overlapping merges,
an overlapping conflict and `history.resolve`, convergence on both machines,
`resolve_file_from_history` rebuilding a file corrupted with git conflict markers, and
`compact_store` trimming an older intermediate object. It finishes with a live `HistoryServer` on
`127.0.0.1:0`, pushing `desk-a`'s saved edit and pulling it into `desk-b` with `history.sync`, then
stopping the server to show a local edit succeeding non-fatally while `history.status` reports
`remote_error` and `history.sync` fails cleanly.

[examples/editor](../../examples/editor/) ends in the editor's History tab: it lists the changes
the example made, opens the newest and reverts it, keeps a snapshot with Enter in the label field,
then moves the crate and restores the snapshot, which puts the crate back.
