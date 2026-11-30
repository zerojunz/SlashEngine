# Sky atmosphere

A planet's air and a layer of clouds, worked out for each pixel in the clustered renderer, the
default `rendering.renderer`. [main.scene.json](main.scene.json) is the meadow of
[sky-3d](../sky-3d/) in a 320x180 window, its camera tilted up a little. Its `environment` entity
has:

- A `SkyAtmosphere` with Earth's defaults: the `sun` entity's light scattered by the air and the
  haze and absorbed by ozone, marched through 100 kilometers of air over a planet 6360 kilometers
  across. The sky is blue overhead and paler toward the horizon, with the sun's disk in it.
- A `VolumetricClouds` with `coverage` 0.45: a layer from 1500 to 4000 meters up, of noise the
  wind (10 meters a second along x) carries by game time, lit by the sun and, on their shadowed
  sides, by the sky.

[calls.jsonl](calls.jsonl) drives it the way an agent does over MCP or JSON-RPC, and
[results.jsonl](results.jsonl) holds the replies:

- `frame.capture` draws the frame on the CPU, so it needs no GPU and gives the same pixels on
  every machine. `points` reads the sky overhead, the far left low over the hills, and two places
  in the clouds. `path` saves it as `shots/midday.png`.
- `step` 600 ticks is ten seconds of game time: the clouds move 100 meters, and the sky overhead
  changes as they do.
- Turning the `sun` down to 0.03 radians over the horizon makes a sunset: its light comes through
  so much air that the sky round it is orange, the clouds are lit pink from below, and the sky
  overhead darkens (`shots/sunset.png`).
- Moving the camera 8000 meters up, above the clouds, shows them from above, the horizon lower
  and the sky overhead darker, as less air is above it (`shots/above.png`).

The compatibility renderer (`"renderer": "compatibility"`, and always with the OpenGL drivers)
draws the same sky. The atmosphere is worked out linear in both.
