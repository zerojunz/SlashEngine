# Runtime virtual textures

A terrain can draw its ground from a cache of baked tiles instead of blending its layers at every
pixel, with decals drawn into the same tiles once rather than over the ground each frame.
[main.scene.json](main.scene.json) is a 128 meter meadow, tinted by a
[color map](textures/meadow.color.png), under a `ground_cache` entity with a `VirtualTexture3D`
over the same area. Its child `road` is a `Decal` 140 meters long with a
[road texture](textures/road.png).

[calls.jsonl](calls.jsonl) drives it the way an agent does over MCP or JSON-RPC, and
[results.jsonl](results.jsonl) holds the replies:

- The first `frame.capture` bakes four tiles (`tiles_per_frame`), the root and the first finer
  ones; the terrain's 16 chunks draw from them. Its `virtual_tiles` count is the tiles drawn.
- The next two captures refine: 7, then 10 tiles. The first sample point is on the road, grey;
  the second on the meadow, green. The third capture saves `shots/road.png`.
- `component.set` turns the road. What the tiles were baked from has changed, so they are baked
  again from the root: the next capture draws 4 tiles, and the first point is meadow now.

Decals under a `VirtualTexture3D` draw only into its tiles, not in the clustered renderer.
