# Audio occlusion

A radio behind a pillar sounds quieter and muffled, as Unreal's sound occlusion does.
[calls.jsonl](calls.jsonl) sends the calls an agent makes over MCP or JSON-RPC and
[results.jsonl](results.jsonl) holds the replies:

1. The radio, a `SoundPlayer3D` with `occlusion_enabled`, plays ten meters ahead and six to the
   right of the listener, with a clear line past the pillar: `audio.state` shows no `occlusion`.
2. The radio moves behind the pillar. Each tick a ray from the listener finds the pillar's body,
   and over `occlusion_fade_seconds` (0.1, six ticks) the radio fades to blocked: halfway after
   three ticks, then fully, 6 dB quieter with its high shelf 18 dB lower (`filter_db`).
3. With `occlusion_mask` set to layer 2, which the pillar isn't on, the radio is clear again.

See [scene format](../../docs/reference/scene-format.md#3d-sound).
