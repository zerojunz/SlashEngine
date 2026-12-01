# Virtual shadows

A sun's shadows as Unreal's virtual shadow maps. [main.scene.json](main.scene.json) is a
colonnade: two rows of twelve pillars, 10 meters apart, running 110 meters away from the camera,
under a `SunLight3D` whose `directional_shadow_mode` is `"virtual"`:

```json
"sun": {"components": {
  "SunLight3D": {"directional_shadow_max_distance": 120.0, "directional_shadow_mode": "virtual",
                 "light_color": [1.0, 0.95, 0.85, 1.0], "shadow_enabled": true},
  "Transform3D": {"rotation": [-0.6, -1.1, 0.0]}
}}
```

The sun's shadow map is a clipmap of four squares round the camera: the last reaches
`directional_shadow_max_distance` (120 meters) each way and each before it is half as wide, so the
first is 15 meters each way. Each square is cut into 16 by 16 pages, and each frame only the pages
the camera's view reaches are drawn, each into a tile of the shadow atlas
([project.json](project.json) makes it 2048 texels, so 128-texel tiles) that a page table points
to. Near the camera a texel covers about 1.6 centimeters, and in the last square about 12.

[calls.jsonl](calls.jsonl) drives it the way an agent does over MCP or JSON-RPC, and
[results.jsonl](results.jsonl) holds the replies:

- `frame.capture` reads the shadows of the nearest two pillars and of the next pair down the
  colonnade, all dark; the sunlit face of a pillar; and the open ground.
- `component.set` switches the sun to `"parallel_4_splits"`, four cascades, and the same points
  read the same: virtual shadows land where cascades do.
- Back to `"virtual"` with `directional_shadow_max_distance` 12: the clipmap now ends 12 meters
  from the camera, so the shadow of the second pair, further than that, is gone and the ground
  there is lit.

`frame.capture` draws on the CPU, shadow pages included, so it gives the same pixels on every
machine; `tests/test_shadow.cpp` holds the GPU devices to the same pixels.
