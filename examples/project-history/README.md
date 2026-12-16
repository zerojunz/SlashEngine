# Project history

Every command that changes a scene or a project file is recorded in `.slash/history`, field by
field and file by file, and a session's edits are grouped into changes
([project history](../../docs/reference/history.md)). In [main.cpp](main.cpp) a session opens a
two-entity project, adds a crate and moves and turns it, and then a text file is edited outside
the engine. `history.log` lists both changes newest first, `history.show` opens the newest one (the
outside edit) with its file's unified line diff and sizes, and `history.status` says what the store holds.
The clock and writer are fixed, so [expected.txt](expected.txt) repeats.

```text
history.log {}
{"changes":[{"client":"outside","entities":[],"entries":1,"files":["notes.txt"],...},...]}
history.show {"id":"..."}
{"change":{...},"entries":[{"command":"outside","files":{"notes.txt":{"after_bytes":30,"before_bytes":23,"diff":"--- before\n+++ after\n@@ -1,2 +1,2 @@\n first line\n-second line\n+second line edited\n"}},...}]}
history.status {}
{"bytes":...,"changes":2,"dir":".slash/history","entries":4,"mode":"local","open_change":{"entries":1,"id":"...","label":"outside"},...}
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
- `project.json`'s `history` object turns recording off (`"mode": "off"`) or keeps it in a shared
  folder (`"mode": "shared"`). Every host that serves a session opens a recorder unless its mode
  is off.
