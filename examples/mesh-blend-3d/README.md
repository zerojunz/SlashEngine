# Mesh blending

`MeshBlend3D` softens the seams where meshes cross, as the clustered renderer draws them.
[main.scene.json](main.scene.json) has a meadow in a 160x90 window with a boulder sunk into it and
a wall standing on it, all blending, and [project.json](project.json) sets
`rendering.mesh_blend` to high quality and adds a `boulder` profile:

- `ground` blends with the `large` profile (0.2 meters each side of a seam).
- `boulder` uses the project's `boulder` profile: 0.3 meters, noise 0.6 that breaks its seam's
  line up in world space, and a bias of 0.4 that spreads the rock onto the grass more than the
  grass climbs the rock. The smaller of two meshes' sizes wins, so its seam with the ground is
  0.2 meters each side.
- `wall` and `wall_cap` use the `small` profile and share `group` 1, so the wall blends into the
  ground while the cap's edge on it stays crisp.

[calls.jsonl](calls.jsonl) drives it the way an agent does over MCP or JSON-RPC, and
[results.jsonl](results.jsonl) holds the replies:

```text
frame.capture {"points":[[50,53],[50,55],[50,57],[110,44],[110,45],[80,80]]}
{"colors":[[0.42,0.416,0.365,1],[0.392,0.439,0.302,1],[0.388,0.482,0.251,1],
 [0.455,0.349,0.188,1],[0.412,0.478,0.212,1],[0.384,0.498,0.212,1]],"drawn":{"meshes":4},...}
```

- The first `frame.capture` reads down through the boulder's foot (gray turning green), the
  wall's foot and the open meadow.
- `component.set` turns the boulder's `MeshBlend3D` off: the second capture sees its foot go back
  to plain rock against grass, (0.392, 0.373, 0.357) where it was (0.392, 0.439, 0.302), while
  the wall and meadow stay the same.
- `component.set` gives the wall the `extra_large` profile: the third capture sees grass reach
  further up its foot, (0.439, 0.404, 0.196) where it was (0.455, 0.349, 0.188). The ground's
  `large` size is now the smaller, so the seam takes it.

`rendering.mesh_blend`'s `debug` draws the seams, slots, sizes or weights to tune by, and its
`fade_start` and `fade_end` fade blending out with distance. The compatibility renderer draws
none of it.
