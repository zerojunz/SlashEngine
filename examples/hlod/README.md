# Hierarchical LODs

Far away, a group of models draws as one: a coarse stand-in made of them all takes their place,
so a village is a couple of draws instead of a dozen. [main.scene.json](main.scene.json) is six
houses under a `village` entity, each a [model recipe](models/house.model.json) of walls and a
round roof.

[calls.jsonl](calls.jsonl) drives it the way an agent does over MCP or JSON-RPC, and
[results.jsonl](results.jsonl) holds the replies:

- `hlod.build` merges the village's models into `main.village_hlod.glb`: each surface at a
  coarser LOD, placed where its house is, one surface per material, 252 triangles for the
  houses' 792. It makes the
  `village_hlod` entity at the middle of the village with a `VisibilityRange3D` whose `begin` is
  30 meters, and sets each house's `VisibilityRange3D` `parent` to it.
- Up close, `frame.capture` draws the houses' 12 surfaces and the ground; the stand-in's two are
  `out_of_range`.
- With the camera 60 meters back, the stand-in draws its two surfaces and the houses' 12 are out
  of range.
- `entity.get` shows a house's `VisibilityRange3D`, its `parent` the stand-in.

Building again updates the same stand-in, and `undo` takes back the file and the entities.
