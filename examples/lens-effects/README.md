# Lens effects

A street at night filmed through a lens: chromatic aberration, a lens flare, a vignette and film
grain, set on the camera's `CameraLens`. [main.scene.json](main.scene.json) is the neon signs of
[glow-3d](../glow-3d/) in a 320x180 window, with the environment's glow on, which the flare is
made from.

The camera's `CameraLens` sets:

- `chromatic_aberration` 0.01: red and blue split apart by up to 1% of the frame toward its edges.
- `lens_flare` 0.6: the glow of the signs is reflected through the frame's middle as four ghosts
  (`lens_flare_ghosts`) and a halo ring (`lens_flare_halo`).
- `vignette` 0.4: the corners darken.

[calls.jsonl](calls.jsonl) drives it the way an agent does over MCP or JSON-RPC, and
[results.jsonl](results.jsonl) holds the replies:

- `frame.capture` draws the frame on the CPU, lens effects included, so it needs no GPU and gives
  the same pixels on every machine. `points` reads the frame's middle, the ground at the bottom
  left, the ground under the cyan sign and the sign's left edge. The flare's ghosts of the pink
  sign land in the middle and under the cyan sign, and its halo, cyan from that sign, on the
  ground at the bottom left; the vignette darkens what is around them. At the sign's edge, red
  is read from farther out, so it's redder there. `path` saves the frame as `shots/lens.png`.
- `component.set` turns the three effects off, and the same points read the plain frame: the
  middle and the ground under the cyan sign lose the pink ghosts, the bottom left is black, and
  the sign's edge is cyan.
- `film_grain` 0.08 adds noise, read at three pixels next to each other.
- `step` moves one tick on, and the grain's pattern changes with it, while a replay of the same
  ticks draws the same grain.

The compatibility renderer (`"renderer": "compatibility"`, and always with the OpenGL drivers)
has no lens effects.
