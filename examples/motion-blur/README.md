# Motion blur

Neon signs on a street at night, smeared by `CameraLens`'s motion blur in the clustered renderer,
the default `rendering.renderer`. [main.scene.json](main.scene.json) is the street of
[glow-3d](../glow-3d/) in a 320x180 window, its camera's `CameraLens` set to:

- `motion_blur` 1: what moved since the frame before is blurred along its whole move, as a
  shutter open for the whole frame (0.5 is half of it).
- `motion_blur_max` 0.1: no blur is longer than a tenth of the frame's width, 32 pixels.

[calls.jsonl](calls.jsonl) drives it the way an agent does over MCP or JSON-RPC, and
[results.jsonl](results.jsonl) holds the replies:

- `frame.capture` draws the frame on the CPU, so it needs no GPU and gives the same pixels on
  every machine. Each capture is the next frame, so what moved between two captures blurs.
  `points` reads the cyan sign's left of center, its middle and its right, and the pink sign. The
  first capture has no frame before, so nothing blurs.
- `component.set` moves the cyan sign 0.3 meters right, about 14 pixels, and the next capture
  smears it back over where it was: its middle is dimmer, and its glow, made from the blurred
  world, is weaker around it. `path` saves it as `shots/moving.png`.
- The capture after that is sharp again: nothing moved since.
- Turning the camera a little smears the whole frame, the signs and the wall behind them, by the
  camera's move; where nothing drew, as the sky, blurs by it too. It's saved as
  `shots/turning.png`.
- `motion_blur` 0, with the camera turned back, draws it sharp.

Each pixel takes the longest blur of its own and of the pixels around it that are no farther away
and whose blur reaches it, so a moving sign smears over the wall behind it as well as over
itself. The compatibility renderer (`"renderer": "compatibility"`, and always with the OpenGL
drivers) has no motion blur.

## Make the signs glow before they blur

Set the current camera's `Camera3D.compositor` to
[`glow-first.pipeline.json`](glow-first.pipeline.json) and repeat the first four calls on a fresh
scene. Compare the halo around the moving cyan sign in `shots/moving.png`. The default pipeline
builds the halo from the blurred sign. The alternate order uses its sharp edges for glow and
applies motion blur to the scene color before tonemapping combines the two. Clear the camera's
`compositor` to restore the original sequence.
