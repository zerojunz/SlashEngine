# Spline mesh

A road and a guard rail laid along a curve, as Unreal's `SplineMeshComponent`: each is one short
model, [models/road.obj](models/road.obj) (a slab 3 meters wide and 2 long) and
[models/rail.obj](models/rail.obj) (a bar on a post), that a `SplineMesh3D` bends along the
`Spline3D` of [main.scene.json](main.scene.json).

```json
"road": {"components": {
  "Spline3D": {"points": [
    {"out": [0.0, 0.0, -5.0], "position": [-4.0, 0.0, 4.0]},
    {"in": [0.0, 0.0, 5.0], "position": [4.0, 0.0, -9.0]}
  ]},
  "SplineMesh3D": {"end_scale": [0.6, 1.0], "mesh": "models/road.obj"},
  "Transform3D": {"children": ["rail"]}
}}
```

The road's `SplineMesh3D` is on the path itself; the rail is the path's child, so it bends along
its parent's curve. Both tile: as many whole copies of the model as fit, end to end, each
squeezed a little to fill the curve, the model's z along the curve and its x and y across and up.
`end_scale` narrows both to 0.6 of their width by the far end, so the rail keeps to the road's
edge.

[calls.jsonl](calls.jsonl) drives it the way an agent does over MCP or JSON-RPC, and
[results.jsonl](results.jsonl) holds the replies:

- `spline_mesh.get` on the road and the rail: the curve's length, how many copies fit and each
  one's length, the vertices and triangles they make and their bounds.
- `frame.capture` reads the road in the middle of the picture.
- `component.set` raises the far end of the curve into a hill; the road and rail are bent again
  and `spline_mesh.get` shows the rail's bounds now reach up the hill.
- The rail is cut back to the first 8 meters (`end`), narrowing to 0.8 there as the road does:
  4 copies now, each a post and 2 meters of bar. The last `frame.capture` finds grass in the
  middle of the picture: the hill lifted the road there up the screen.

A copy bends only at its vertices: these models are boxes, so each copy is straight between its
ends and the curve is made of 2 meter pieces. `"mode": "stretch"` lays one copy along the whole
stretch, so a model meant for it needs rings of vertices along its length.

Drawing reports a `SplineMesh3D` with no mesh, a model that doesn't load, no path, a model with no
length along its `forward_axis` or more than 4096 copies.
