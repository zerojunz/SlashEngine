# USD and Alembic models

USD and Alembic files, converted for the engine as [`.blend` files](../blend-models/) are: it
never reads one itself. It runs the artist's own Blender in the background, which starts from an
empty scene, imports the file with Blender's own USD or Alembic importer and exports it as glTF,
and draws that. No USD, Alembic or Blender code is linked into the engine or shipped with a game.
[main.scene.json](main.scene.json) stands two toadstools on the grass, one from
`models/toadstool.usda` and one from `models/toadstool.abc`, each a `Model3D` whose `mesh` names
the file:

```json
"from_usd": {
  "components": {
    "Model3D": {"mesh": "models/toadstool.usda"},
    "Transform3D": {"position": [-0.6, 0.0, 0.0]}
  }
}
```

[calls.jsonl](calls.jsonl) opens the scene, inspects both files (`model.inspect` gives their
meshes, materials and bounds, read from the glTF Blender made) and captures the frame: both caps
are red.

- `.usd`, `.usda`, `.usdc` and `.usdz` files import with `bpy.ops.wm.usd_import`, and `.abc`
  files with `bpy.ops.wm.alembic_import`, with Blender's defaults (a USD stage's up axis and
  meters per unit; an Alembic file as it is at its first frame).
- The glTF is kept in `.slash/imported/` beside the file's name and a hash of it, and used until
  the file changes, as for `.blend` files; `slash-cli export` ships it in the file's place.

This example runs without Blender: tests set `SLASH_BLENDER_PATH` to a stand-in
([tests/fake_blender.cpp](../../tests/fake_blender.cpp)), and the two model files are stand-ins
it reads, a glTF document after a `BLENDER-fake` line, so they aren't real USD or Alembic files.
The stand-in refuses a USD or Alembic file that the script opens rather than imports.

See [scene-format.md](../../docs/reference/scene-format.md#usd-and-alembic-models).
